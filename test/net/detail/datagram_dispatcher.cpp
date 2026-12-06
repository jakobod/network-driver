/**
 *  @author    Jakob Otto
 *  @file      datagram_dispatcher.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released
 under
 *             the GNU GPL3 License.
 */

#include "net/detail/datagram_dispatcher.hpp"

#include "net/application.hpp"
#include "net/error.hpp"
#include "net/ip/v4_endpoint.hpp"

#include "util/byte_literals.hpp"

#include "net_test.hpp"

#include <functional>
#include <system_error>
#include <utility>
#include <vector>

using namespace net;
using namespace net::ip;
using namespace net::detail;
using namespace util::byte_literals;

namespace {

struct test_state {
  std::size_t factory_calls{0};
  std::size_t init_calls{0};
  std::size_t produce_calls{0};
  std::size_t has_more_data_calls{0};
  std::size_t consume_calls{0};
  std::size_t handle_timeout_calls{0};
  std::vector<v4_endpoint> enqueued_endpoints;
};

struct application_mock {
  application_mock(test_state& state) : state_{state} {}

  std::error_code init(auto& parent, const util::config&) {
    ++state_.init_calls;
    parent.set_timeout_in(10ms);
    parent.set_timeout_at(std::chrono::steady_clock::now() + 10ms);
    return {};
  }

  manager_result produce(auto& parent) {
    ++state_.produce_calls;
    parent.enqueue(util::const_byte_span{});
    return manager_result::ok;
  }

  bool has_more_data() const noexcept {
    ++state_.has_more_data_calls;
    return false;
  }

  manager_result consume(auto&, util::const_byte_span) {
    ++state_.consume_calls;
    return manager_result::ok;
  }

  manager_result handle_timeout(auto&, uint64_t) {
    ++state_.handle_timeout_calls;
    return manager_result::ok;
  }

private:
  test_state& state_;
};

using dispatcher_type = datagram_dispatcher<application_mock>;

struct datagram_dispatcher_test : public testing::Test {
  dispatcher_type make_dispatcher() {
    auto factory = [this] {
      ++state.factory_calls;
      return application_mock{state};
    };
    dispatcher_type disp{std::move(factory)};
    EXPECT_NO_ERROR(disp.init(*this, cfg));
    return disp;
  }

  void enqueue(util::const_byte_span, v4_endpoint ep) {
    state.enqueued_endpoints.push_back(ep);
  }

  std::uint64_t set_timeout_in(std::chrono::steady_clock::duration) {
    return timeout_in_id;
  }

  std::uint64_t set_timeout_at(std::chrono::steady_clock::time_point) {
    return timeout_at_id;
  }

  util::config cfg;
  test_state state;
  static constexpr std::uint64_t timeout_in_id = 1;
  static constexpr std::uint64_t timeout_at_id = 1;
};

} // namespace

TEST_F(datagram_dispatcher_test, init) {
  auto disp = make_dispatcher();
  EXPECT_EQ(state.factory_calls, 0ull);
  EXPECT_EQ(state.init_calls, 0ull);
  EXPECT_EQ(state.produce_calls, 0ull);
  EXPECT_EQ(state.has_more_data_calls, 0ull);
  EXPECT_EQ(state.consume_calls, 0ull);
  EXPECT_EQ(state.handle_timeout_calls, 0ull);
  EXPECT_EQ(state.enqueued_endpoints.size(), 0ull);
}

TEST_F(datagram_dispatcher_test, consume) {
  auto disp = make_dispatcher();
  v4_endpoint ep{v4_address::localhost, 12345};
  EXPECT_EQ(disp.consume(*this, util::byte_span{}, ep), manager_result::ok);
  EXPECT_EQ(state.factory_calls, 1ull);
  EXPECT_EQ(state.init_calls, 1ull);
  EXPECT_EQ(state.produce_calls, 0ull);
  EXPECT_EQ(state.has_more_data_calls, 0ull);
  EXPECT_EQ(state.consume_calls, 1ull);
  EXPECT_EQ(state.handle_timeout_calls, 0ull);
  EXPECT_EQ(state.enqueued_endpoints.size(), 0ull);
}

TEST_F(datagram_dispatcher_test, produce) {
  auto disp = make_dispatcher();
  v4_endpoint ep{v4_address::localhost, 12345};
  EXPECT_EQ(disp.consume(*this, util::byte_span{}, ep), manager_result::ok);
  // Now a single application is contained in the dispatcher, try producing
  EXPECT_EQ(disp.produce(*this), manager_result::ok);

  EXPECT_EQ(state.factory_calls, 1ull);
  EXPECT_EQ(state.init_calls, 1ull);
  EXPECT_EQ(state.produce_calls, 1ull);
  EXPECT_EQ(state.has_more_data_calls, 0ull);
  EXPECT_EQ(state.consume_calls, 1ull);
  EXPECT_EQ(state.handle_timeout_calls, 0ull);
  EXPECT_EQ(state.enqueued_endpoints.size(), 1ull);
}

TEST_F(datagram_dispatcher_test, set_timeout_in) {
  auto disp = make_dispatcher();
  v4_endpoint ep{v4_address::localhost, 12345};
  EXPECT_EQ(disp.consume(*this, util::byte_span{}, ep), manager_result::ok);
  EXPECT_EQ(disp.handle_timeout(*this, timeout_in_id), manager_result::ok);

  EXPECT_EQ(state.factory_calls, 1ull);
  EXPECT_EQ(state.init_calls, 1ull);
  EXPECT_EQ(state.produce_calls, 0ull);
  EXPECT_EQ(state.has_more_data_calls, 0ull);
  EXPECT_EQ(state.consume_calls, 1ull);
  EXPECT_EQ(state.handle_timeout_calls, 1ull);
  EXPECT_EQ(state.enqueued_endpoints.size(), 0ull);
}

TEST_F(datagram_dispatcher_test, set_timeout_at) {
  auto disp = make_dispatcher();
  v4_endpoint ep{v4_address::localhost, 12345};
  EXPECT_EQ(disp.consume(*this, util::byte_span{}, ep), manager_result::ok);
  EXPECT_EQ(disp.handle_timeout(*this, timeout_at_id), manager_result::ok);

  EXPECT_EQ(state.factory_calls, 1ull);
  EXPECT_EQ(state.init_calls, 1ull);
  EXPECT_EQ(state.produce_calls, 0ull);
  EXPECT_EQ(state.has_more_data_calls, 0ull);
  EXPECT_EQ(state.consume_calls, 1ull);
  EXPECT_EQ(state.handle_timeout_calls, 1ull);
  EXPECT_EQ(state.enqueued_endpoints.size(), 0ull);
}

// -- Close reasons of peers ---------------------------------------------------

namespace {

constexpr std::byte fail_marker{0xFF};
constexpr std::byte error_marker{0xFE};

const auto custom_reason = std::make_error_code(std::errc::protocol_error);

/// What happened to the closing_peer applications, which have ids in the order
/// of their creation.
struct peer_log {
  std::size_t num_created{0};
  std::vector<std::pair<std::size_t, std::error_code>> closed;
  std::vector<std::size_t> consumed;
  std::vector<std::size_t> produced;
  std::vector<std::size_t> timeouts;
  bool act_in_close{false}; ///< Enqueues and sets a timeout in handle_close
  std::uint64_t close_timeout_id{0}; ///< Returned to handle_close
  std::error_code init_error;
  std::function<void()> on_init;
  std::function<void(std::size_t)> on_callback; ///< In consume and produce
};

struct closing_peer {
  closing_peer(peer_log& log, std::size_t id) : log_{&log}, id_{id} {
    // nop
  }

  std::error_code init(auto& parent, const util::config&) {
    parent.set_timeout_in(10ms);
    if (log_->on_init) {
      log_->on_init();
    }
    return log_->init_error;
  }

  manager_result produce(auto&) {
    log_->produced.push_back(id_);
    if (log_->on_callback) {
      log_->on_callback(id_);
    }
    return manager_result::ok;
  }

  bool has_more_data() const noexcept { return false; }

  manager_result consume(auto& parent, util::const_byte_span data) {
    log_->consumed.push_back(id_);
    if (log_->on_callback) {
      log_->on_callback(id_);
    }
    if (!data.empty() && (data.front() == fail_marker)) {
      return parent.fail(custom_reason);
    }
    if (!data.empty() && (data.front() == error_marker)) {
      return manager_result::error;
    }
    return manager_result::ok;
  }

  manager_result handle_timeout(auto&, uint64_t) {
    log_->timeouts.push_back(id_);
    return manager_result::ok;
  }

  void handle_close(auto& parent, std::error_code reason) {
    log_->closed.emplace_back(id_, reason);
    if (log_->act_in_close) {
      parent.enqueue(util::const_byte_span{});
      log_->close_timeout_id = parent.set_timeout_in(10ms);
    }
  }

private:
  peer_log* log_;
  std::size_t id_;
};

using closing_dispatcher = datagram_dispatcher<closing_peer>;
using peer_type = datagram_endpoint_wrapper<closing_peer>;

/// The transport below the dispatcher.
struct dispatcher_close_test : public testing::Test {
  dispatcher_close_test()
    : disp{[this] { return closing_peer{log, log.num_created++}; }} {
    EXPECT_NO_ERROR(disp.init(*this, cfg));
  }

  void enqueue(util::const_byte_span, v4_endpoint) { ++num_enqueued; }

  std::uint64_t set_timeout_in(std::chrono::steady_clock::duration) {
    return last_timeout_id = next_timeout_id++;
  }

  std::uint64_t set_timeout_at(std::chrono::steady_clock::time_point) {
    return last_timeout_id = next_timeout_id++;
  }

  manager_result send(v4_endpoint ep, std::byte first_byte = std::byte{0}) {
    const util::byte_array<1> data{first_byte};
    return disp.consume(*this, data, ep);
  }

  util::config cfg;
  peer_log log;
  closing_dispatcher disp;
  std::size_t num_enqueued{0};
  std::uint64_t next_timeout_id{0};
  std::uint64_t last_timeout_id{0};
  const v4_endpoint alice{v4_address::localhost, 1111};
  const v4_endpoint bob{v4_address::localhost, 2222};
  const std::error_code socket_reason
    = std::make_error_code(std::errc::network_down);
};

using close_list = std::vector<std::pair<std::size_t, std::error_code>>;

static_assert(closable_application<closing_dispatcher, dispatcher_close_test>);

} // namespace

TEST_F(dispatcher_close_test, peer_error_closes_only_that_peer) {
  EXPECT_EQ(send(alice), manager_result::ok);
  EXPECT_EQ(send(bob, error_marker), manager_result::ok);
  EXPECT_EQ(log.closed, (close_list{{1, error::application_failed}}));
  EXPECT_EQ(send(alice), manager_result::ok);
  EXPECT_EQ(log.consumed, (std::vector<std::size_t>{0, 1, 0}));
  // Bob starts over with a new application
  EXPECT_EQ(send(bob), manager_result::ok);
  EXPECT_EQ(log.num_created, 3);
  EXPECT_EQ(log.closed.size(), 1);
}

TEST_F(dispatcher_close_test, fail_reports_the_given_reason) {
  EXPECT_EQ(send(bob, fail_marker), manager_result::ok);
  EXPECT_EQ(log.closed, (close_list{{0, custom_reason}}));
}

TEST_F(dispatcher_close_test, timeout_of_removed_peer_is_dropped) {
  EXPECT_EQ(send(bob), manager_result::ok);
  const auto timeout_of_init = last_timeout_id;
  EXPECT_EQ(send(bob, error_marker), manager_result::ok);
  EXPECT_EQ(disp.handle_timeout(*this, timeout_of_init), manager_result::ok);
  EXPECT_TRUE(log.timeouts.empty());
}

TEST_F(dispatcher_close_test, removed_peer_is_inert) {
  log.act_in_close = true;
  EXPECT_EQ(send(bob, error_marker), manager_result::ok);
  ASSERT_EQ(log.closed.size(), 1);
  // Neither the data nor the timeout reached the transport
  EXPECT_EQ(num_enqueued, 0);
  EXPECT_EQ(next_timeout_id, 1);
  EXPECT_EQ(log.close_timeout_id, peer_type::inert_timeout_id);
  // The next peer of the endpoint must not get the timeout of the old one
  EXPECT_EQ(send(bob), manager_result::ok);
  EXPECT_EQ(disp.handle_timeout(*this, log.close_timeout_id),
            manager_result::ok);
  EXPECT_TRUE(log.timeouts.empty());
}

TEST_F(dispatcher_close_test, peers_closed_with_the_socket_are_inert) {
  log.act_in_close = true;
  EXPECT_EQ(send(alice), manager_result::ok);
  EXPECT_EQ(send(bob), manager_result::ok);
  const auto num_timeouts = next_timeout_id;
  disp.handle_close(*this, socket_reason);
  ASSERT_EQ(log.closed.size(), 2);
  EXPECT_EQ(num_enqueued, 0);
  EXPECT_EQ(next_timeout_id, num_timeouts);
}

TEST_F(dispatcher_close_test, no_handle_close_after_failed_init) {
  log.init_error = std::make_error_code(std::errc::invalid_argument);
  EXPECT_EQ(send(bob), manager_result::ok);
  const auto timeout_of_init = last_timeout_id;
  EXPECT_TRUE(log.consumed.empty());
  EXPECT_TRUE(log.closed.empty());
  EXPECT_EQ(disp.handle_timeout(*this, timeout_of_init), manager_result::ok);
  EXPECT_TRUE(log.timeouts.empty());
}

TEST_F(dispatcher_close_test, socket_close_reaches_every_peer) {
  EXPECT_EQ(send(alice), manager_result::ok);
  EXPECT_EQ(send(bob), manager_result::ok);
  disp.handle_close(*this, socket_reason);
  EXPECT_THAT(log.closed,
              testing::UnorderedElementsAre(std::pair{0uz, socket_reason},
                                            std::pair{1uz, socket_reason}));
  // A closed dispatcher ignores every call
  disp.handle_close(*this, socket_reason);
  EXPECT_EQ(send(alice, error_marker), manager_result::ok);
  EXPECT_EQ(disp.produce(*this), manager_result::ok);
  EXPECT_EQ(disp.handle_timeout(*this, last_timeout_id), manager_result::ok);
  EXPECT_EQ(log.closed.size(), 2);
  EXPECT_EQ(log.consumed.size(), 2);
  EXPECT_TRUE(log.produced.empty());
  EXPECT_TRUE(log.timeouts.empty());
}

TEST_F(dispatcher_close_test, socket_closes_in_consume_of_a_peer) {
  EXPECT_EQ(send(alice), manager_result::ok);
  EXPECT_EQ(send(bob), manager_result::ok);
  // The socket fails while the peer that is about to fail runs
  log.on_callback = [this](std::size_t) {
    disp.handle_close(*this, socket_reason);
  };
  EXPECT_EQ(send(bob, error_marker), manager_result::ok);
  EXPECT_THAT(log.closed,
              testing::UnorderedElementsAre(std::pair{0uz, socket_reason},
                                            std::pair{1uz, socket_reason}));
}

TEST_F(dispatcher_close_test, socket_closes_in_produce_of_a_peer) {
  EXPECT_EQ(send(alice), manager_result::ok);
  EXPECT_EQ(send(bob), manager_result::ok);
  log.on_callback = [this](std::size_t) {
    disp.handle_close(*this, socket_reason);
  };
  EXPECT_EQ(disp.produce(*this), manager_result::ok);
  // Producing stops with the peer that closed the socket
  EXPECT_EQ(log.produced.size(), 1);
  EXPECT_EQ(log.closed.size(), 2);
}

TEST_F(dispatcher_close_test, socket_closes_in_init_of_a_peer) {
  log.on_init = [this] { disp.handle_close(*this, socket_reason); };
  EXPECT_EQ(send(bob), manager_result::ok);
  // The application of the peer was initialized after all, so it is told
  EXPECT_EQ(log.closed, (close_list{{0, socket_reason}}));
  EXPECT_TRUE(log.consumed.empty());
}
