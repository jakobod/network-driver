/**
 *  @author    Jakob Otto
 *  @file      multiplexer.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net_test.hpp"

#include "net/ip/v4_address.hpp"
#include "net/ip/v4_endpoint.hpp"

#include "net/error.hpp"
#include "net/manager_result.hpp"
#include "net/multiplexer.hpp"
#include "net/socket/pipe_socket.hpp"
#include "net/socket/stream_socket.hpp"
#include "net/socket/tcp_stream_socket.hpp"
#include "net/socket_guard.hpp"
#include "net/socket_manager_factory.hpp"

#include "util/config.hpp"
#include "util/error.hpp"
#include "util/intrusive_ptr.hpp"

#include <chrono>
#include <memory>
#include <system_error>
#include <thread>
#include <tuple>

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

struct dummy_socket_manager : public detail::event_handler {
  dummy_socket_manager(net::socket handle,
                       detail::multiplexer_base* mpx,
                       test_state& state)
    : detail::event_handler(handle, mpx), state_{state} {
    // nop
  }

  manager_result handle_read_event() override {
    util::byte_array<1024> buf;
    state_.read_event_handled = true;
    if (state_.register_for_writing) {
      register_writing();
    }
    return (read(handle<stream_socket>(), buf) > 0) ? manager_result::ok
                                                    : manager_result::error;
  }

  manager_result handle_write_event() override {
    util::byte_array<1024> buf;
    state_.write_event_handled = true;
    EXPECT_EQ(write(handle<stream_socket>(), buf), buf.size());
    return manager_result::done;
  }

  manager_result handle_timeout(uint64_t timeout_id) override {
    state_.handled_timeouts.push_back(timeout_id);
    if (state_.reset_timeouts) {
      EXPECT_EQ(set_timeout_in(1ms), timeout_id + 1);
    }
    return manager_result::ok;
  }

private:
  test_state& state_;
};

/// What happened to a closing_manager. Shared, as it outlives the manager.
struct close_log {
  std::vector<std::error_code> reasons; ///< One entry per handle_close call
  std::size_t num_managers_in_close{0}; ///< Count of the mpx in handle_close
  std::size_t num_timeouts{0};
  bool destroyed{false};
};

using close_log_ptr = std::shared_ptr<close_log>;

/// A raw manager that logs its removal and whose reactions the tests set.
struct closing_manager : public detail::event_handler {
  closing_manager(net::socket handle,
                  detail::multiplexer_base* mpx,
                  close_log_ptr log)
    : detail::event_handler(handle, mpx), log_{std::move(log)} {
    // nop
  }

  ~closing_manager() override { log_->destroyed = true; }

  std::error_code init(const util::config& cfg) override {
    if (auto err = detail::event_handler::init(cfg)) {
      return err;
    }
    return on_init ? on_init(*this) : std::error_code{};
  }

  manager_result handle_read_event() override {
    util::byte_array<64> buf;
    if (read(handle<stream_socket>(), buf) == 0) {
      record_close_reason(error::peer_closed);
      return manager_result::done;
    }
    return on_read ? on_read(*this) : manager_result::ok;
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
  std::function<manager_result(closing_manager&)> on_read;
  std::function<void(closing_manager&)> on_close;

private:
  close_log_ptr log_;
};

using closing_manager_ptr = util::intrusive_ptr<closing_manager>;

/// Fails the test when the whole multiplexer fails.
struct checked_multiplexer : public multiplexer {
  void handle_error(std::error_code err) override {
    ADD_FAILURE() << "handle_error: " << err.message();
    multiplexer::handle_error(err);
  }
};

// -- Test fixture -------------------------------------------------------------

struct multiplexer_test : public testing::Test {
  multiplexer_test() {
    auto factory = [this](net::socket handle, detail::multiplexer_base* mpx) {
      return util::make_intrusive<dummy_socket_manager>(handle, mpx, state);
    };
    EXPECT_EQ(mpx.init(std::move(factory), util::config{}), std::error_code{});
    mpx.set_thread_id(std::this_thread::get_id());
    default_num_socket_managers = mpx.num_socket_managers();
  }

  tcp_stream_socket connect_to_mpx() {
    auto sock = UNPACK_EXPRESSION(make_connected_tcp_stream_socket(
      v4_endpoint{v4_address::localhost, mpx.port()}));
    EXPECT_EQ(nonblocking(sock, true), std::error_code{});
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

  checked_multiplexer mpx;
  size_t default_num_socket_managers;
  test_state state;
  std::vector<socket_guard<stream_socket>> peers;
};

void send_byte(stream_socket handle) {
  util::byte_array<1> buf{};
  ASSERT_EQ(write(handle, buf), 1);
}

bool write_all(net::tcp_stream_socket handle, util::byte_span data) {
  while (!data.empty()) {
    const auto res = write(handle, data);
    if (res > 0) {
      data = data.subspan(res);
    } else if (!net::last_socket_error_is_temporary()) {
      return false;
    }
  }
  return true;
}

bool read_all(net::tcp_stream_socket handle, util::byte_span data) {
  while (!data.empty()) {
    const auto res = read(handle, data);
    if (res > 0) {
      data = data.subspan(res);
    } else if (!net::last_socket_error_is_temporary()) {
      return false;
    }
  }
  return true;
}

} // namespace

TEST_F(multiplexer_test, mpx_shuts_down_correctly) {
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

TEST_F(multiplexer_test, mpx_accepts_connections) {
  std::array<tcp_stream_socket, 10> sockets;
  ASSERT_NE(mpx.port(), 0);
  for (auto& sock : sockets) {
    const auto num_managers = mpx.num_socket_managers();
    sock = connect_to_mpx();
    ASSERT_TRUE(poll_until(
      [&] { return mpx.num_socket_managers() == (num_managers + 1); }));
  }
  EXPECT_EQ(mpx.num_socket_managers(), default_num_socket_managers + 10);

  for (auto sock : sockets) {
    close(sock);
  }
}

TEST_F(multiplexer_test, manager_removed_after_disconnect) {
  {
    socket_guard guard{connect_to_mpx()};
    ASSERT_TRUE(poll_until([&] {
      return (mpx.num_socket_managers() == (default_num_socket_managers + 1));
    }));
  }
  EXPECT_TRUE(poll_until([&] {
    return (mpx.num_socket_managers() == default_num_socket_managers);
  }));
}

TEST_F(multiplexer_test, event_handling) {
  // Connect to the multiplexer and trigger it for accepting the connection
  const socket_guard guard{connect_to_mpx()};
  enable_register_for_writing();
  ASSERT_TRUE(poll_until([this] {
    return (mpx.num_socket_managers() == (default_num_socket_managers + 1));
  }));
  // Write all data and check if it will be received by the mpx
  util::byte_array<1024> buf;
  ASSERT_TRUE(write_all(guard.get(), buf));
  ASSERT_TRUE(poll_until([this] { return has_handled_read_event(); }));
  ASSERT_FALSE(has_handled_write_event());
  // Check the mgr was enabled for writing, trigger it and read from the
  ASSERT_EQ(mpx.num_socket_managers(), default_num_socket_managers + 1);
  ASSERT_TRUE(poll_until([this] { return has_handled_write_event(); }));
  ASSERT_TRUE(read_all(guard.get(), buf));
}

TEST_F(multiplexer_test, chained_timeouts) {
  const std::vector<uint64_t> expected_result{0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
  auto sockets = UNPACK_EXPRESSION(make_stream_socket_pair());
  enable_reconfigure_timeouts();
  auto mgr
    = util::make_intrusive<dummy_socket_manager>(sockets.first, &mpx, state);
  mpx.add(mgr, operation::read);
  EXPECT_EQ(mgr->set_timeout_in(1ms), 0);
  ASSERT_TRUE(poll_until(
    [&] { return state.handled_timeouts.size() >= expected_result.size(); },
    true,
    20));
  EXPECT_EQ(state.handled_timeouts, expected_result);
}

TEST_F(multiplexer_test, multiple_timeouts_at_once) {
  const std::vector<uint64_t> expected_result{0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
  auto sockets = UNPACK_EXPRESSION(make_stream_socket_pair());
  auto mgr
    = util::make_intrusive<dummy_socket_manager>(sockets.first, &mpx, state);
  mpx.add(mgr, operation::read);
  auto when = std::chrono::steady_clock::now() + 1ms;
  for (size_t i = 0; i < expected_result.size(); ++i) {
    EXPECT_EQ(mgr->set_timeout_at(when), i);
    when += 1ms;
  }
  EXPECT_TRUE(poll_until(
    [&] { return state.handled_timeouts.size() >= expected_result.size(); },
    true,
    100));
  EXPECT_EQ(state.handled_timeouts, expected_result);
}

// TODO: Implement test that checks pipe-reading and  writing for adding and
// removing socket_managers from the pollset.

TEST_F(multiplexer_test, timeouts_at_the_same_time) {
  const std::vector<uint64_t> expected_result{0, 1, 2};
  auto sockets = UNPACK_EXPRESSION(make_stream_socket_pair());
  auto mgr
    = util::make_intrusive<dummy_socket_manager>(sockets.first, &mpx, state);
  mpx.add(mgr, operation::read);
  const auto when = std::chrono::steady_clock::now() + 1ms;
  for (const auto id : expected_result) {
    EXPECT_EQ(mgr->set_timeout_at(when), id);
  }
  std::this_thread::sleep_for(5ms);
  poll_until([] { return false; });
  EXPECT_EQ(state.handled_timeouts, expected_result);
  close(sockets.second);
}

TEST_F(multiplexer_test, timeout_of_removed_manager) {
  auto sockets = UNPACK_EXPRESSION(make_stream_socket_pair());
  auto mgr
    = util::make_intrusive<dummy_socket_manager>(sockets.first, &mpx, state);
  mpx.add(mgr, operation::read);
  mgr->set_timeout_in(50ms);
  close(sockets.second);
  ASSERT_TRUE(poll_until(
    [&] { return mpx.num_socket_managers() == default_num_socket_managers; }));
  std::this_thread::sleep_for(60ms);
  EXPECT_NO_THROW(EXPECT_EQ(mpx.poll_once(false), std::error_code{}));
  EXPECT_TRUE(state.handled_timeouts.empty());
}

TEST_F(multiplexer_test, reads_again_after_writing) {
  const socket_guard guard{connect_to_mpx()};
  enable_register_for_writing();
  ASSERT_TRUE(poll_until([this] {
    return (mpx.num_socket_managers() == (default_num_socket_managers + 1));
  }));
  util::byte_array<1024> buf;
  for (int i = 0; i < 3; ++i) {
    state.read_event_handled = false;
    state.write_event_handled = false;
    ASSERT_TRUE(write_all(guard.get(), buf));
    ASSERT_TRUE(poll_until([this] {
      return has_handled_read_event() && has_handled_write_event();
    }));
    ASSERT_TRUE(read_all(guard.get(), buf));
  }
}

TEST_F(multiplexer_test, reads_data_sent_before_disconnect) {
  {
    const socket_guard guard{connect_to_mpx()};
    ASSERT_TRUE(poll_until([this] {
      return (mpx.num_socket_managers() == (default_num_socket_managers + 1));
    }));
    util::byte_array<1024> buf;
    ASSERT_TRUE(write_all(guard.get(), buf));
  }
  EXPECT_TRUE(poll_until([this] {
    return (mpx.num_socket_managers() == default_num_socket_managers);
  }));
  EXPECT_TRUE(has_handled_read_event());
}

TEST_F(multiplexer_test, keeps_its_own_config) {
  multiplexer other;
  auto cfg = std::make_unique<util::config>();
  ASSERT_FALSE(cfg->add_config_entry("key", std::int64_t{42}));
  auto factory = [this](net::socket handle, detail::multiplexer_base* mpx) {
    return util::make_intrusive<dummy_socket_manager>(handle, mpx, state);
  };
  ASSERT_EQ(other.init(std::move(factory), *cfg), std::error_code{});
  EXPECT_NE(std::addressof(other.cfg()), cfg.get());
  cfg.reset();
  EXPECT_EQ(other.cfg().get_or("key", std::int64_t{0}), 42);
}

TEST_F(multiplexer_test, init_twice) {
  EXPECT_EQ(mpx.init(multiplexer::manager_factory{}, util::config{}),
            error::already_initialized);
}

TEST_F(multiplexer_test, init_rejects_invalid_config) {
  auto factory = [this](net::socket handle, detail::multiplexer_base* mpx) {
    return util::make_intrusive<dummy_socket_manager>(handle, mpx, state);
  };
  for (const std::int64_t port : {-1, 65536, 1'000'000}) {
    multiplexer other;
    util::config cfg;
    ASSERT_FALSE(cfg.add_config_entry("multiplexer.port", port));
    EXPECT_EQ(other.init(factory, cfg), error::invalid_port) << port;
  }
  multiplexer other;
  util::config cfg;
  ASSERT_FALSE(cfg.add_config_entry("multiplexer.port", std::string{"x"}));
  EXPECT_EQ(other.init(factory, cfg), util::error::wrong_type);
}

// -- Removal and close reasons ------------------------------------------------

TEST_F(multiplexer_test, handle_close_after_removal) {
  const auto custom = std::make_error_code(std::errc::protocol_error);
  const auto no_buffers = std::make_error_code(std::errc::no_buffer_space);
  const std::vector<
    std::pair<std::function<manager_result(closing_manager&)>, std::error_code>>
    cases{
      {[](closing_manager&) { return manager_result::error; },
       error::application_failed},
      {[](closing_manager&) { return manager_result::done; },
       error::closed_by_application},
      {[custom](closing_manager& mgr) { return mgr.fail(custom); }, custom},
      // The default of the error verdict keeps a warning
      {[no_buffers](closing_manager& mgr) { return mgr.fail(no_buffers); },
       no_buffers},
  };
  for (const auto& [on_read, expected] : cases) {
    auto log = std::make_shared<close_log>();
    auto mgr = make_closing_manager(log);
    mgr->on_read = on_read;
    mpx.add(std::move(mgr), operation::read);
    send_byte(peers.back().get());
    ASSERT_TRUE(poll_until([&] { return !log->reasons.empty(); }));
    EXPECT_EQ(log->reasons, std::vector{expected});
    EXPECT_EQ(log->num_managers_in_close, default_num_socket_managers);
    EXPECT_TRUE(log->destroyed);
  }
}

TEST_F(multiplexer_test, add_and_shutdown_in_handle_close) {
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
  first->on_read = [](closing_manager&) { return manager_result::error; };
  first->on_close = [&](closing_manager&) {
    add_canceled_manager(); // Before the shutdown, so it is registered
    mpx.shutdown();
  };
  mpx.add(std::move(first), operation::read);
  ASSERT_EQ(mpx.num_socket_managers(), default_num_socket_managers + 3);

  send_byte(first_peer);
  ASSERT_TRUE(poll_until([&] { return mpx.num_socket_managers() == 0; }));
  EXPECT_EQ(first_log->reasons,
            std::vector<std::error_code>{error::application_failed});
  ASSERT_EQ(canceled_logs.size(), 3);
  for (const auto& log : canceled_logs) {
    EXPECT_EQ(log->reasons,
              std::vector{std::make_error_code(std::errc::operation_canceled)});
    EXPECT_TRUE(log->destroyed);
  }
  ASSERT_EQ(dropped_logs.size(), 3);
  for (const auto& log : dropped_logs) {
    EXPECT_TRUE(log->reasons.empty());
    EXPECT_TRUE(log->destroyed);
  }
}

TEST_F(multiplexer_test, closed_manager_is_inert) {
  auto log = std::make_shared<close_log>();
  auto mgr = make_closing_manager(log);
  mgr->on_read = [](closing_manager&) { return manager_result::error; };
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
  EXPECT_EQ(log->num_timeouts, 0);
  EXPECT_EQ(mgr->mask(), operation::none);
  EXPECT_FALSE(mpx.shutting_down());
}

TEST_F(multiplexer_test, init_triggers_close) {
  {
    // The only reference is passed to add, which must keep the manager alive
    const auto err = std::make_error_code(std::errc::invalid_argument);
    auto log = std::make_shared<close_log>();
    auto mgr = make_closing_manager(log);
    mgr->on_init = [err](closing_manager&) { return err; };
    mpx.add(std::move(mgr), operation::read);
    EXPECT_EQ(log->reasons, std::vector{err});
    EXPECT_EQ(log->num_managers_in_close, default_num_socket_managers);
    EXPECT_TRUE(log->destroyed);
  }
  {
    // A shutdown during init removes the manager before it gets enabled
    auto log = std::make_shared<close_log>();
    auto mgr = make_closing_manager(log);
    mgr->on_init = [](closing_manager& self) {
      self.mpx()->shutdown();
      return std::error_code{};
    };
    mpx.add(mgr, operation::read);
    EXPECT_EQ(log->reasons,
              std::vector{std::make_error_code(std::errc::operation_canceled)});
    EXPECT_TRUE(mgr->closed());
    EXPECT_EQ(mgr->mask(), operation::none);
  }
}

TEST_F(multiplexer_test, init_fails_after_closing_its_manager) {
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
}

TEST_F(multiplexer_test, many_closes_in_one_iteration) {
  static constexpr std::size_t num_managers = 40;
  std::vector<close_log_ptr> logs;
  for (std::size_t i = 0; i < num_managers; ++i) {
    logs.push_back(std::make_shared<close_log>());
    mpx.add(make_closing_manager(logs.back()), operation::read);
  }
  ASSERT_EQ(mpx.num_socket_managers(),
            default_num_socket_managers + num_managers);
  peers.clear();
  EXPECT_TRUE(poll_until(
    [&] { return mpx.num_socket_managers() == default_num_socket_managers; }));
  for (const auto& log : logs) {
    EXPECT_EQ(log->reasons, std::vector<std::error_code>{error::peer_closed});
  }
  EXPECT_EQ(mpx.poll_once(false), std::error_code{});
}

#if defined(LIB_NET_EPOLL)

TEST_F(multiplexer_test, hangup_without_registered_events) {
  auto log = std::make_shared<close_log>();
  mpx.add(make_closing_manager(log), operation::none);
  peers.back().reset();
  ASSERT_TRUE(poll_until([&] { return !log->reasons.empty(); }));
  EXPECT_EQ(log->reasons, std::vector<std::error_code>{error::peer_closed});
}

TEST_F(multiplexer_test, hangup_of_pipe_is_peer_closed) {
  auto [reader, writer] = UNPACK_EXPRESSION(make_pipe());
  socket_guard writer_guard{writer};
  auto log = std::make_shared<close_log>();
  mpx.add(util::make_intrusive<closing_manager>(reader, &mpx, log),
          operation::read);
  writer_guard.reset();
  ASSERT_TRUE(poll_until([&] { return !log->reasons.empty(); }));
  EXPECT_EQ(log->reasons, std::vector<std::error_code>{error::peer_closed});
}

TEST_F(multiplexer_test, del_of_unknown_handle_is_harmless) {
  // Both managers hang up in the same poll. The first one shuts the
  // multiplexer down, which removes the other one before its event is handled.
  std::vector<close_log_ptr> logs;
  for (int i = 0; i < 2; ++i) {
    logs.push_back(std::make_shared<close_log>());
    auto mgr = make_closing_manager(logs.back());
    mgr->on_close = [this](closing_manager&) { mpx.shutdown(); };
    mpx.add(std::move(mgr), operation::none);
  }
  peers.clear();
  EXPECT_EQ(mpx.poll_once(false), std::error_code{});
  std::vector<std::error_code> reasons;
  for (const auto& log : logs) {
    ASSERT_EQ(log->reasons.size(), 1);
    reasons.push_back(log->reasons.front());
  }
  EXPECT_THAT(reasons,
              testing::UnorderedElementsAre(std::error_code{error::peer_closed},
                                            std::make_error_code(
                                              std::errc::operation_canceled)));
}

#endif
