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

  multiplexer mpx;
  size_t default_num_socket_managers;
  test_state state;
};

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
