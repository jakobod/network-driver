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
#  include "net/socket/tcp_stream_socket.hpp"
#  include "net/socket_guard.hpp"

#  include "util/config.hpp"
#  include "util/intrusive_ptr.hpp"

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
  dummy_socket_manager(net::socket handle, detail::multiplexer_base* mpx,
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
  manager_result handle_completion(operation op, int res,
                                   std::uint64_t) override {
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
        write_buffer_.insert(write_buffer_.end(), read_buffer_.begin(),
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

  bool poll_until(const std::function<bool()>& predicate, bool blocking = false,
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

  detail::uring_multiplexer mpx;
  size_t default_num_socket_managers;
  test_state state;
  util::config cfg;
};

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
  ASSERT_TRUE(nonblocking(guard.get(), true));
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
  auto mgr = util::make_intrusive<dummy_socket_manager>(sockets.first, &mpx,
                                                        state);
  mpx.add(mgr, operation::read);
  EXPECT_EQ(mgr->set_timeout_in(10ms), 0);
  ASSERT_TRUE(poll_until(
    [&] { return state.handled_timeouts.size() >= expected_result.size(); },
    true, 20));
  EXPECT_EQ(state.handled_timeouts, expected_result);
}

TEST_F(uring_multiplexer_test, multiple_timeouts) {
  const std::vector<uint64_t> expected_result{0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
  auto sockets = UNPACK_EXPRESSION(make_stream_socket_pair());
  auto mgr = util::make_intrusive<dummy_socket_manager>(sockets.first, &mpx,
                                                        state);
  mpx.add(mgr, operation::read);
  auto duration = 10ms;
  for (size_t i = 0; i < expected_result.size(); ++i) {
    EXPECT_EQ(mgr->set_timeout_in(duration), i);
    duration += 10ms;
  }
  ASSERT_TRUE(poll_until(
    [&] { return state.handled_timeouts.size() >= expected_result.size(); },
    true, 20));
  EXPECT_EQ(state.handled_timeouts, expected_result);
}

TEST_F(uring_multiplexer_test, more_submissions_than_ring_entries) {
  auto sockets = UNPACK_EXPRESSION(make_stream_socket_pair());
  auto mgr = util::make_intrusive<dummy_socket_manager>(sockets.first, &mpx,
                                                        state);
  for (int i = 0; i < 100; ++i) {
    ASSERT_TRUE(mpx.submit_poll_read(*mgr).first);
  }
  close(sockets.second);
}

TEST_F(uring_multiplexer_test, releases_managers_on_destruction) {
  auto sockets = UNPACK_EXPRESSION(make_stream_socket_pair());
  const socket_guard guard{sockets.second};
  ASSERT_TRUE(nonblocking(guard.get(), true));
  {
    detail::uring_multiplexer other;
    auto factory = [](net::socket,
                      detail::uring_multiplexer*) -> detail::uring_manager_ptr {
      return nullptr;
    };
    ASSERT_EQ(other.init(std::move(factory), cfg), std::error_code{});
    other.set_thread_id(std::this_thread::get_id());
    other.add(util::make_intrusive<dummy_socket_manager>(sockets.first, &other,
                                                         state),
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

#endif
