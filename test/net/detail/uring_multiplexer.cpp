/**
 *  @author    Jakob Otto
 *  @file      multiplexer.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#if defined(LIB_NET_URING)

#  include "net_test.hpp"

#  include "net/detail/manager_base.hpp"
#  include "net/detail/stream_transport.hpp"
#  include "net/detail/uring_manager.hpp"
#  include "net/detail/uring_multiplexer.hpp"

#  include "net/ip/v4_address.hpp"
#  include "net/ip/v4_endpoint.hpp"

#  include "net/error.hpp"
#  include "net/manager_result.hpp"
#  include "net/socket/stream_socket.hpp"
#  include "net/socket/tcp_accept_socket.hpp"
#  include "net/socket/tcp_stream_socket.hpp"
#  include "net/socket/udp_datagram_socket.hpp"
#  include "net/socket_guard.hpp"

#  include "util/config.hpp"
#  include "util/intrusive_ptr.hpp"

#  include <algorithm>
#  include <chrono>
#  include <gmock/gmock.h>
#  include <memory>
#  include <system_error>
#  include <thread>
#  include <tuple>

using namespace net;
using namespace net::ip;
using namespace std::chrono_literals;

namespace {

/// Shared state between actors in this test.
struct test_state {
  bool read_event_handled{false};
  bool write_event_handled{false};
  std::vector<uint64_t> handled_timeouts;
  bool register_for_writing{false};
  bool reset_timeouts{false};
};

/// Real implementation of socket manager for integration-style tests.
struct dummy_socket_manager : public detail::uring_manager {
  dummy_socket_manager(net::socket handle,
                       detail::multiplexer_base* mpx,
                       test_state& state)
    : detail::uring_manager(handle, mpx), state_{state} {
    min_read_size_ = 1024;
    received_ = 0;
    read_buffer_.resize(1024);
  }

  manager_result enable(operation op) override {
    switch (op) {
      case operation::read: {
        manager_base::mask_add(operation::read);
        auto [success, submission_id]
          = manager_base::mpx<detail::uring_multiplexer>()->submit_read(
            *this, read_buffer_);
        return success ? manager_result::ok : manager_result::error;
      }
      case operation::write: {
        manager_base::mask_add(operation::write);
        auto [success, submission_id]
          = manager_base::mpx<detail::uring_multiplexer>()->submit_write(
            *this, write_buffer_);
        return success ? manager_result::ok : manager_result::error;
      }
      default:
        LOG_ERROR("pollset_updater enabled for operation other than "
                  "operation::read/operation::write");
        return manager_result::error;
    }
  }

  /// Handle data from completed uring operations
  manager_result
  handle_completion(operation op, int res, std::uint64_t) override {
    switch (op) {
      case operation::read:
        return handle_read_completion(res);
      case operation::write:
        return handle_write_completion(res);
      default:
        return manager_result::error;
    }
  }

  manager_result handle_timeout(uint64_t timeout_id) override {
    state_.handled_timeouts.push_back(timeout_id);
    if (state_.reset_timeouts) {
      EXPECT_EQ(set_timeout_in(1ms), timeout_id + 1);
    }
    return manager_result::ok;
  }

private:
  manager_result handle_read_completion(int res) {
    state_.read_event_handled = true;
    if (res < 0) {
      return manager_result::error;
    } else if (res == 0) {
      return manager_result::done;
    }

    received_ += res;
    if (received_ >= min_read_size_) {
      if (state_.register_for_writing) {
        write_buffer_.insert(write_buffer_.end(),
                             read_buffer_.begin(),
                             read_buffer_.begin() + res);
        manager_base::mpx<detail::uring_multiplexer>()->submit_write(
          *this, write_buffer_);
        received_ = 0;
      }
    }
    manager_base::mpx<detail::uring_multiplexer>()->submit_read(*this,
                                                                read_buffer_);
    return manager_result::ok;
  }

  manager_result handle_write_completion(int res) {
    state_.write_event_handled = true;
    if (res < 0) {
      return manager_result::error;
    }
    write_buffer_.erase(write_buffer_.begin(), write_buffer_.begin() + res);
    if (!write_buffer_.empty()) {
      manager_base::mpx<detail::uring_multiplexer>()->submit_write(
        *this, write_buffer_);
      return manager_result::ok;
    }
    return manager_result::done;
  }

  util::byte_buffer read_buffer_;
  util::byte_buffer write_buffer_;

  std::size_t received_{0};
  std::size_t min_read_size_{0};

  test_state& state_;
};

/// What happened to a closing_manager. Shared, as it outlives the manager.
struct close_log {
  std::vector<std::error_code> reasons; ///< One entry per handle_close call
  std::vector<operation> enabled;       ///< Operations passed to enable
  std::size_t num_managers_in_close{0}; ///< Count of the mpx in handle_close
  std::size_t num_completions{0};
  std::size_t num_timeouts{0};
  bool destroyed{false};
};

using close_log_ptr = std::shared_ptr<close_log>;

/// A raw manager that logs its removal and whose reactions the tests set.
/// Reading submits a read, writing a poll for writing.
struct closing_manager : public detail::uring_manager {
  closing_manager(net::socket handle,
                  detail::multiplexer_base* mpx,
                  close_log_ptr log)
    : detail::uring_manager(handle, mpx), log_{std::move(log)} {
    // nop
  }

  ~closing_manager() override { log_->destroyed = true; }

  std::error_code init(const util::config& cfg) override {
    if (auto err = detail::uring_manager::init(cfg)) {
      return err;
    }
    return on_init ? on_init(*this) : std::error_code{};
  }

  manager_result enable(operation op) override {
    log_->enabled.push_back(op);
    if (on_enable) {
      return on_enable(*this, op);
    }
    auto* mpx = manager_base::mpx<detail::uring_multiplexer>();
    switch (op) {
      case operation::read:
        return mpx->submit_read(*this, buf_).first ? manager_result::ok
                                                   : manager_result::error;
      case operation::write:
        return mpx->submit_poll_write(*this).first ? manager_result::ok
                                                   : manager_result::error;
      default:
        return manager_result::error;
    }
  }

  manager_result
  handle_completion(operation op, int res, std::uint64_t) override {
    ++log_->num_completions;
    if ((op == operation::read) && (res == 0)) {
      record_close_reason(error::peer_closed);
      return manager_result::done;
    }
    return on_completion ? on_completion(*this, op) : manager_result::ok;
  }

  manager_result handle_timeout(uint64_t) override {
    ++log_->num_timeouts;
    return manager_result::ok;
  }

  void handle_close(std::error_code reason) noexcept override {
    EXPECT_TRUE(closed());
    EXPECT_EQ(mask(), operation::none);
    log_->reasons.push_back(reason);
    log_->num_managers_in_close = mpx()->num_socket_managers();
    if (on_close) {
      on_close(*this);
    }
  }

  std::function<std::error_code(closing_manager&)> on_init;
  std::function<manager_result(closing_manager&, operation)> on_enable;
  std::function<manager_result(closing_manager&, operation)> on_completion;
  std::function<void(closing_manager&)> on_close;

private:
  close_log_ptr log_;
  util::byte_array<64> buf_;
};

using closing_manager_ptr = util::intrusive_ptr<closing_manager>;

/// Fails the test when the whole multiplexer fails.
struct checked_uring_multiplexer : public detail::uring_multiplexer {
  void handle_error(std::error_code err) override {
    ADD_FAILURE() << "handle_error: " << err.message();
    detail::uring_multiplexer::handle_error(err);
  }
};

// --Test fixture --------------------------------------------------------------

struct uring_multiplexer_test : public testing::Test {
  uring_multiplexer_test() {
    auto factory = [this](net::socket handle, detail::multiplexer_base* mpx) {
      return util::make_intrusive<dummy_socket_manager>(handle, mpx, state);
    };
    EXPECT_EQ(mpx.init(std::move(factory), cfg), std::error_code{});
    mpx.set_thread_id(std::this_thread::get_id());
    default_num_socket_managers = mpx.num_socket_managers();
  }

  tcp_stream_socket connect_to_mpx() {
    auto sock = UNPACK_EXPRESSION(make_connected_tcp_stream_socket(
      v4_endpoint{v4_address::localhost, mpx.port()}));
    return sock;
  }

  bool poll_until(const std::function<bool()>& predicate,
                  bool blocking = false,
                  const std::size_t max_num_polls = 10) {
    std::size_t num_polls = 0;
    do {
      EXPECT_EQ(mpx.poll_once(blocking), std::error_code{});
    } while (!predicate() && (num_polls++ < max_num_polls));
    return predicate();
  }

  void enable_register_for_writing() { state.register_for_writing = true; }

  void enable_reconfigure_timeouts() { state.reset_timeouts = true; }

  bool has_handled_read_event() const { return state.read_event_handled; }

  bool has_handled_write_event() const { return state.write_event_handled; }

  /// Creates a closing_manager on a new socket pair, whose other end is the
  /// last entry of peers.
  closing_manager_ptr make_closing_manager(close_log_ptr log) {
    auto [first, second] = UNPACK_EXPRESSION(make_stream_socket_pair());
    peers.emplace_back(second);
    return util::make_intrusive<closing_manager>(first, &mpx, std::move(log));
  }

  checked_uring_multiplexer mpx;
  size_t default_num_socket_managers;
  test_state state;
  util::config cfg;
  std::vector<socket_guard<stream_socket>> peers;
};

void send_byte(stream_socket handle) {
  util::byte_array<1> buf{};
  ASSERT_EQ(write(handle, buf), 1);
}

} // namespace

TEST_F(uring_multiplexer_test, mpx_shuts_down_correctly) {
  EXPECT_EQ(mpx.num_socket_managers(), default_num_socket_managers);
  // Enforce a shutdown event being written to the pipe
  mpx.set_thread_id();
  mpx.shutdown();
  // No shutdown should have been initiated - All managers must still be present
  ASSERT_EQ(mpx.num_socket_managers(), default_num_socket_managers);
  // Now become the mpx thread again and poll until all mgrs are deleted
  mpx.set_thread_id(std::this_thread::get_id());
  ASSERT_TRUE(poll_until([&] { return mpx.num_socket_managers() == 0; }));
}

TEST_F(uring_multiplexer_test, mpx_accepts_connections) {
  std::vector<tcp_stream_socket> sockets;
  ASSERT_NE(mpx.port(), 0);
  for (std::size_t i = 0; i < 10; ++i) {
    const auto num_managers = mpx.num_socket_managers();
    sockets.emplace_back(connect_to_mpx());
    ASSERT_TRUE(poll_until(
      [&] { return mpx.num_socket_managers() == (num_managers + 1); }));
  }
  EXPECT_EQ(mpx.num_socket_managers(), default_num_socket_managers + 10);
  for (auto& handle : sockets) {
    close(handle);
  }
}

TEST_F(uring_multiplexer_test, manager_removed_after_disconnect) {
  {
    socket_guard guard{connect_to_mpx()};
    ASSERT_TRUE(poll_until([&] {
      return (mpx.num_socket_managers() == (default_num_socket_managers + 1));
    }));
  }
  ASSERT_TRUE(poll_until([&] {
    return (mpx.num_socket_managers() == default_num_socket_managers);
  }));
}

TEST_F(uring_multiplexer_test, event_handling) {
  // Connect to the multiplexer and trigger it for accepting the connection
  const socket_guard guard{connect_to_mpx()};
  ASSERT_EQ(nonblocking(guard.get(), true), std::error_code{});
  enable_register_for_writing();
  ASSERT_TRUE(poll_until([this] {
    return (mpx.num_socket_managers() == (default_num_socket_managers + 1));
  }));
  // Write all data and check if it will be received by the mpx
  util::byte_array<1024> buf;
  {
    const auto result = test::write_all(guard.get(), buf);
    ASSERT_EQ(result, manager_result::done);
  }
  ASSERT_TRUE(poll_until([this] { return has_handled_read_event(); }));
  ASSERT_FALSE(has_handled_write_event());
  // Check the mgr was enabled for writing, trigger it and read from the
  ASSERT_EQ(mpx.num_socket_managers(), default_num_socket_managers + 1);
  ASSERT_TRUE(poll_until([this] { return has_handled_write_event(); }));
  {
    const auto result = test::read_all(guard.get(), buf);
    ASSERT_EQ(result, manager_result::ok);
  }
}

TEST_F(uring_multiplexer_test, resetting_timeout) {
  const std::vector<uint64_t> expected_result{0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
  auto sockets = UNPACK_EXPRESSION(make_stream_socket_pair());
  enable_reconfigure_timeouts();
  auto mgr
    = util::make_intrusive<dummy_socket_manager>(sockets.first, &mpx, state);
  mpx.add(mgr, operation::read);
  EXPECT_EQ(mgr->set_timeout_in(10ms), 0);
  ASSERT_TRUE(poll_until(
    [&] { return state.handled_timeouts.size() >= expected_result.size(); },
    true,
    20));
  EXPECT_EQ(state.handled_timeouts, expected_result);
}

TEST_F(uring_multiplexer_test, multiple_timeouts) {
  const std::vector<uint64_t> expected_result{0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
  auto sockets = UNPACK_EXPRESSION(make_stream_socket_pair());
  auto mgr
    = util::make_intrusive<dummy_socket_manager>(sockets.first, &mpx, state);
  mpx.add(mgr, operation::read);
  auto duration = 10ms;
  for (size_t i = 0; i < expected_result.size(); ++i) {
    EXPECT_EQ(mgr->set_timeout_in(duration), i);
    duration += 10ms;
  }
  ASSERT_TRUE(poll_until(
    [&] { return state.handled_timeouts.size() >= expected_result.size(); },
    true,
    20));
  EXPECT_EQ(state.handled_timeouts, expected_result);
}

TEST_F(uring_multiplexer_test, more_submissions_than_ring_entries) {
  auto sockets = UNPACK_EXPRESSION(make_stream_socket_pair());
  auto mgr
    = util::make_intrusive<dummy_socket_manager>(sockets.first, &mpx, state);
  for (int i = 0; i < 100; ++i) {
    ASSERT_TRUE(mpx.submit_poll_read(*mgr).first);
  }
  close(sockets.second);
}

TEST_F(uring_multiplexer_test, releases_managers_on_destruction) {
  auto sockets = UNPACK_EXPRESSION(make_stream_socket_pair());
  const socket_guard guard{sockets.second};
  ASSERT_EQ(nonblocking(guard.get(), true), std::error_code{});
  {
    detail::uring_multiplexer other;
    auto factory = [](net::socket,
                      detail::uring_multiplexer*) -> detail::uring_manager_ptr {
      return nullptr;
    };
    ASSERT_EQ(other.init(std::move(factory), cfg), std::error_code{});
    other.set_thread_id(std::this_thread::get_id());
    other.add(
      util::make_intrusive<dummy_socket_manager>(sockets.first, &other, state),
      operation::read);
    ASSERT_EQ(other.poll_once(false), std::error_code{});
  }
  // The peer must notice that the connection has been closed
  util::byte_array<1> buf;
  EXPECT_EQ(read(guard.get(), buf), 0);
}

TEST_F(uring_multiplexer_test, init_twice) {
  EXPECT_EQ(mpx.init(detail::uring_multiplexer::manager_factory{}, cfg),
            error::already_initialized);
}

// -- Removal and close reasons ------------------------------------------------

TEST_F(uring_multiplexer_test, handle_close_after_removal) {
  const auto custom = std::make_error_code(std::errc::protocol_error);
  const auto no_buffers = std::make_error_code(std::errc::no_buffer_space);
  const std::vector<
    std::pair<std::function<manager_result(closing_manager&, operation)>,
              std::error_code>>
    cases{
      {[](closing_manager&, operation) { return manager_result::error; },
       error::application_failed},
      {[](closing_manager&, operation) { return manager_result::done; },
       error::closed_by_application},
      {[custom](closing_manager& mgr, operation) { return mgr.fail(custom); },
       custom},
      // The default of the error verdict keeps a warning
      {[no_buffers](closing_manager& mgr, operation) {
         return mgr.fail(no_buffers);
       },
       no_buffers},
  };
  for (const auto& [on_completion, expected] : cases) {
    auto log = std::make_shared<close_log>();
    auto mgr = make_closing_manager(log);
    mgr->on_completion = on_completion;
    mpx.add(std::move(mgr), operation::read);
    send_byte(peers.back().get());
    ASSERT_TRUE(poll_until([&] { return !log->reasons.empty(); }));
    EXPECT_EQ(log->reasons, std::vector{expected});
    EXPECT_EQ(log->num_managers_in_close, default_num_socket_managers);
    EXPECT_TRUE(log->destroyed);
  }
}

TEST_F(uring_multiplexer_test, add_and_shutdown_in_handle_close) {
  std::vector<close_log_ptr> canceled_logs;
  std::vector<close_log_ptr> dropped_logs;
  // Adds a manager that tries to add another one and to shut down again when
  // the shutdown closes it
  const auto add_canceled_manager = [&] {
    canceled_logs.push_back(std::make_shared<close_log>());
    auto mgr = make_closing_manager(canceled_logs.back());
    mgr->on_close = [&](closing_manager&) {
      dropped_logs.push_back(std::make_shared<close_log>());
      mpx.add(make_closing_manager(dropped_logs.back()), operation::read);
      mpx.shutdown();
    };
    mpx.add(std::move(mgr), operation::read);
  };
  add_canceled_manager();
  add_canceled_manager();
  auto first_log = std::make_shared<close_log>();
  auto first = make_closing_manager(first_log);
  const auto first_peer = peers.back().get();
  first->on_completion = [](closing_manager&, operation) {
    return manager_result::error;
  };
  first->on_close = [&](closing_manager&) {
    add_canceled_manager(); // Before the shutdown, so it is registered
    mpx.shutdown();
  };
  mpx.add(std::move(first), operation::read);
  ASSERT_EQ(mpx.num_socket_managers(), default_num_socket_managers + 3);

  send_byte(first_peer);
  // The cancelled reads release the managers after the removal
  const auto all_destroyed = [&] {
    return std::ranges::all_of(canceled_logs,
                               [](const auto& log) { return log->destroyed; });
  };
  ASSERT_TRUE(poll_until(
    [&] { return (mpx.num_socket_managers() == 0) && all_destroyed(); }));
  EXPECT_EQ(first_log->reasons,
            std::vector<std::error_code>{error::application_failed});
  ASSERT_EQ(canceled_logs.size(), 3);
  for (const auto& log : canceled_logs) {
    EXPECT_EQ(log->reasons,
              std::vector{std::make_error_code(std::errc::operation_canceled)});
    EXPECT_EQ(log->num_completions, 0);
  }
  ASSERT_EQ(dropped_logs.size(), 3);
  for (const auto& log : dropped_logs) {
    EXPECT_TRUE(log->reasons.empty());
    EXPECT_TRUE(log->destroyed);
  }
}

TEST_F(uring_multiplexer_test, closed_manager_is_inert) {
  auto log = std::make_shared<close_log>();
  auto mgr = make_closing_manager(log);
  mgr->on_completion = [](closing_manager&, operation) {
    return manager_result::error;
  };
  mgr->on_close = [](closing_manager& self) {
    self.register_reading();
    self.register_writing();
    EXPECT_EQ(self.mask(), operation::none);
    self.set_timeout_in(0ms);
  };
  mpx.add(mgr, operation::read);
  send_byte(peers.back().get());
  ASSERT_TRUE(poll_until([&] { return !log->reasons.empty(); }));
  std::this_thread::sleep_for(1ms);
  poll_until([] { return false; }, false, 3);
  EXPECT_EQ(log->reasons.size(), 1);
  EXPECT_EQ(log->enabled, std::vector{operation::read});
  EXPECT_EQ(log->num_timeouts, 0);
  EXPECT_EQ(mgr->mask(), operation::none);
  // No submission is left that keeps the manager alive
  EXPECT_EQ(mgr->ref_count(), 1);
  EXPECT_FALSE(mpx.shutting_down());
}

TEST_F(uring_multiplexer_test, init_triggers_close) {
  {
    // The only reference is passed to add, which must keep the manager alive
    const auto err = std::make_error_code(std::errc::invalid_argument);
    auto log = std::make_shared<close_log>();
    auto mgr = make_closing_manager(log);
    mgr->on_init = [err](closing_manager&) { return err; };
    mpx.add(std::move(mgr), operation::read);
    EXPECT_EQ(log->reasons, std::vector{err});
    EXPECT_EQ(log->num_managers_in_close, default_num_socket_managers);
    EXPECT_TRUE(log->enabled.empty());
    EXPECT_TRUE(log->destroyed);
  }
  {
    // Enqueueing during init fails to submit, which removes the manager
    // before it gets enabled for reading
    auto log = std::make_shared<close_log>();
    auto mgr = make_closing_manager(log);
    mgr->on_init = [](closing_manager& self) {
      self.register_writing();
      return std::error_code{};
    };
    mgr->on_enable = [](closing_manager&, operation) {
      return manager_result::error;
    };
    mpx.add(std::move(mgr), operation::read);
    EXPECT_EQ(log->reasons,
              std::vector<std::error_code>{error::submission_failed});
    EXPECT_EQ(log->enabled, std::vector{operation::write});
    EXPECT_TRUE(log->destroyed);
  }
}

TEST_F(uring_multiplexer_test, init_fails_after_closing_its_manager) {
  // The shutdown removes the manager, so removing it for the init error must
  // be harmless and keep the reason that handle_close got
  auto log = std::make_shared<close_log>();
  auto mgr = make_closing_manager(log);
  mgr->on_init = [](closing_manager& self) {
    self.mpx()->shutdown();
    return std::make_error_code(std::errc::invalid_argument);
  };
  mpx.add(mgr, operation::read);
  const auto canceled = std::make_error_code(std::errc::operation_canceled);
  EXPECT_EQ(log->reasons, std::vector{canceled});
  EXPECT_EQ(mgr->close_reason(), canceled);
  EXPECT_TRUE(log->enabled.empty());
}

TEST_F(uring_multiplexer_test, no_completion_after_close) {
  auto [acceptor, port]
    = UNPACK_EXPRESSION(make_tcp_accept_socket({v4_address::localhost, 0}));
  const socket_guard acceptor_guard{acceptor};
  const socket_guard client{UNPACK_EXPRESSION(
    make_connected_tcp_stream_socket({v4_address::localhost, port}))};
  const auto tcp = UNPACK_EXPRESSION(accept(acceptor));
  const auto udp = UNPACK_EXPRESSION(make_udp_datagram_socket(0)).first;
  for (const net::socket handle : {net::socket{tcp}, net::socket{udp}}) {
    // A read stays pending, as nobody sends anything. Polling for writing
    // completes right away, and its error verdict removes the manager.
    auto log = std::make_shared<close_log>();
    auto mgr = util::make_intrusive<closing_manager>(handle, &mpx, log);
    mgr->on_completion = [](closing_manager&, operation op) {
      EXPECT_EQ(op, operation::poll_write);
      return manager_result::error;
    };
    mpx.add(mgr, operation::read);
    mgr->register_writing();
    mgr = nullptr;
    ASSERT_TRUE(poll_until([&] { return log->destroyed; }));
    EXPECT_EQ(log->num_completions, 1);
    EXPECT_EQ(log->reasons,
              std::vector<std::error_code>{error::application_failed});
  }
  // The destroyed manager closed the TCP connection
  util::byte_array<1> buf;
  EXPECT_EQ(read(client.get(), buf), 0);
}

#endif
