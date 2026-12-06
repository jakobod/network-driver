/**
 *  @author    Jakob Otto
 *  @file      stream_transport.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released
 under
 *             the GNU GPL3 License.
 */

#include "net/detail/stream_transport.hpp"

#include "net/detail/event_handler.hpp"
#if defined(LIB_NET_URING)
#  include "net/detail/uring_manager.hpp"
#endif

#include "net/application.hpp"
#include "net/error.hpp"
#include "net/multiplexer.hpp"
#include "net/receive_policy.hpp"
#include "net/severity.hpp"
#include "net/socket/stream_socket.hpp"
#include "net/socket/tcp_accept_socket.hpp"
#include "net/socket/tcp_stream_socket.hpp"
#include "net/socket_guard.hpp"

#include "net/ip/v4_address.hpp"
#include "net/ip/v4_endpoint.hpp"

#include "util/byte_span.hpp"
#include "util/config.hpp"

#include "multiplexer_mock.hpp"
#include "net_test.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <numeric>
#include <ranges>
#include <system_error>
#include <thread>
#include <vector>

#include <sys/socket.h>

using namespace net;

namespace {

struct test_data {
  util::byte_buffer received;
  util::const_byte_span data;
  uint64_t last_timeout_id;
};

struct dummy_application {
  static constexpr std::size_t min_read_size = 1024;

  dummy_application(test_data& data) : data_(data) {
    // nop
  }

  std::error_code init(auto& parent, const util::config&) {
    parent.configure_next_read(receive_policy::exactly(1024));
    return {};
  }

  manager_result produce(auto& parent) {
    const auto size = std::min(size_t{1024}, data_.data.size());
    parent.enqueue(data_.data.first(size));
    data_.data = data_.data.subspan(size);
    return manager_result::ok;
  }

  bool has_more_data() const noexcept { return !data_.data.empty(); }

  manager_result consume(auto& parent, util::const_byte_span data) {
    data_.received.insert(data_.received.end(), data.begin(), data.end());
    parent.configure_next_read(receive_policy::exactly(min_read_size));
    return manager_result::ok;
  }

  manager_result handle_timeout(auto&, uint64_t id) {
    data_.last_timeout_id = id;
    return manager_result::ok;
  }

private:
  test_data& data_;
};

using event_stream_transport
  = detail::stream_transport<detail::event_handler, dummy_application>;

struct event_stream_transport_test : public testing::Test, public test_data {
  event_stream_transport_test()
    : sockets{UNPACK_EXPRESSION(make_stream_socket_pair())},
      mgr{sockets.first, &mpx, *this} {
    for (size_t i = 0; i < data_buffer.size(); ++i) {
      data_buffer[i] = static_cast<std::byte>(i & 0xFF);
    }
    data = data_buffer;
  }

  ~event_stream_transport_test() {
    close(sockets.first);
    close(sockets.second);
  }

  void SetUp() override {
    ASSERT_EQ(nonblocking(sockets.second, true), std::error_code{});
    ASSERT_EQ(mgr.init(cfg), std::error_code{});
  }

  util::byte_array<32768> data_buffer;
  util::config cfg;
  stream_socket_pair sockets;
  multiplexer_mock mpx;
  event_stream_transport mgr;
};

} // namespace

TEST_F(event_stream_transport_test, init_rejects_negative_settings) {
  for (const std::int64_t value :
       {std::int64_t{-1}, std::numeric_limits<std::int64_t>::min()}) {
    util::config bad;
    ASSERT_FALSE(bad.add_config_entry("transport.max-enqueued-bytes", value));
    EXPECT_EQ(mgr.init(bad), std::errc::invalid_argument) << value;
  }
  util::config zero;
  ASSERT_FALSE(
    zero.add_config_entry("transport.max-enqueued-bytes", std::int64_t{0}));
  EXPECT_EQ(mgr.init(zero), std::error_code{});
}

TEST_F(event_stream_transport_test, handle_read_event) {
  std::thread writer{[this] { test::write_all(sockets.second, data); }};
  while (received.size() < data.size()) {
    const auto read_res = mgr.handle_read_event();
    ASSERT_NE(read_res, manager_result::done);
    ASSERT_NE(read_res, manager_result::error);
  }
  if (writer.joinable()) {
    writer.join();
  }
  EXPECT_TRUE(
    std::equal(received.begin(), received.end(), data_buffer.begin()));
}

TEST_F(event_stream_transport_test, partial_read) {
  while (received.size() < data.size()) {
    const auto ev_res = test::write_all(
      sockets.second,
      data.subspan(
        0, std::min(data.size(), (dummy_application::min_read_size / 2))));
    EXPECT_EQ(ev_res, manager_result::done);
    data = data.subspan(dummy_application::min_read_size / 2);
    const auto read_res = mgr.handle_read_event();
    ASSERT_NE(read_res, manager_result::done);
    ASSERT_NE(read_res, manager_result::error);
  }
  EXPECT_TRUE(
    std::equal(received.begin(), received.end(), data_buffer.begin()));
}

TEST_F(event_stream_transport_test, handle_write_event) {
  size_t received = 0;
  util::byte_array<32768> buf;

  while (received < buf.size()) {
    while (mgr.handle_write_event() == manager_result::ok)
      ;
    const auto read_res = read(
      sockets.second, std::span{buf.data() + received, buf.size() - received});
    ASSERT_GT(read_res, 0);
    received += read_res;
  }
  ASSERT_EQ(received, data_buffer.size());
  EXPECT_EQ(buf, data_buffer);
}

TEST_F(event_stream_transport_test, partial_writes) {
  data = {}; // Only the explicitly enqueued data should be sent
  const int send_buffer_size = 4096;
  ASSERT_EQ(setsockopt(sockets.first.id,
                       SOL_SOCKET,
                       SO_SNDBUF,
                       &send_buffer_size,
                       sizeof(send_buffer_size)),
            0);
  util::byte_buffer expected;
  for (int i = 1; i <= 5; ++i) {
    const util::byte_buffer part(20'000, static_cast<std::byte>(i));
    expected.insert(expected.end(), part.begin(), part.end());
    mgr.enqueue(part);
  }
  util::byte_buffer result;
  util::byte_array<3000> buf;
  for (int i = 0; (i < 10'000) && (result.size() < expected.size()); ++i) {
    ASSERT_NE(mgr.handle_write_event(), manager_result::error);
    const auto res = read(sockets.second, buf);
    if (res > 0) {
      result.insert(result.end(), buf.begin(), buf.begin() + res);
    }
  }
  EXPECT_TRUE(result == expected);
}

TEST_F(event_stream_transport_test, many_small_buffers) {
  data = {};
  // More buffers than can be passed to a single writev call
  static constexpr std::size_t num_buffers = 3000;
  const util::byte_array<1> byte{std::byte{42}};
  for (std::size_t i = 0; i < num_buffers; ++i) {
    mgr.enqueue(byte);
  }
  std::size_t num_received = 0;
  util::byte_array<4096> buf;
  for (int i = 0; (i < 100) && (num_received < num_buffers); ++i) {
    ASSERT_NE(mgr.handle_write_event(), manager_result::error);
    const auto res = read(sockets.second, buf);
    num_received += (res > 0) ? res : 0;
  }
  EXPECT_EQ(num_received, num_buffers);
}

TEST_F(event_stream_transport_test, enqueue_empty_buffer) {
  data = {};
  mgr.enqueue(util::const_byte_span{});
  EXPECT_EQ(mgr.handle_write_event(), manager_result::done);
}

TEST_F(event_stream_transport_test, disconnect) {
  close(this->sockets.second);
  EXPECT_EQ(mgr.handle_read_event(), manager_result::done);
}

TEST_F(event_stream_transport_test, timeout_handling) {
  EXPECT_EQ(mgr.handle_timeout(42), manager_result::ok);
  EXPECT_EQ(last_timeout_id, 42);
}

TEST_F(event_stream_transport_test, disconnect_reports_peer_closed) {
  close(this->sockets.second);
  ASSERT_EQ(mgr.handle_read_event(), manager_result::done);
  EXPECT_EQ(mgr.close_reason(), error::peer_closed);
}

// Applications without handle_close still work, and get no handle_close
static_assert(!closable_application<dummy_application, event_stream_transport>);

#if defined(LIB_NET_URING)

using uring_stream_transport
  = detail::stream_transport<detail::uring_manager, dummy_application>;

struct uring_stream_transport_test : public testing::Test, public test_data {
  uring_stream_transport_test()
    : sockets{UNPACK_EXPRESSION(make_stream_socket_pair())},
      mgr{util::make_intrusive<uring_stream_transport>(sockets.first,
                                                       &mpx,
                                                       *this)} {
    for (size_t i = 0; i < data_buffer.size(); ++i) {
      data_buffer[i] = static_cast<std::byte>(i & 0xFF);
    }
    data = data_buffer;
  }

  ~uring_stream_transport_test() { close(sockets.second); }

  void SetUp() override {
    auto factory = [](net::socket,
                      detail::uring_multiplexer*) -> detail::uring_manager_ptr {
      return nullptr;
    };
    ASSERT_EQ(mpx.init(std::move(factory), cfg), std::error_code{});
    ASSERT_EQ(mgr->init(cfg), std::error_code{});
  }

  util::byte_array<32768> data_buffer;
  util::config cfg;
  stream_socket_pair sockets;
  detail::uring_multiplexer mpx;
  // Pending submissions share the ownership of the manager
  util::intrusive_ptr<uring_stream_transport> mgr;
};

TEST_F(uring_stream_transport_test, handles_received_data) {
  // Continuously fill the buffer of the uring_manager with the desired number
  // of bytes and trigger handling
  while (!data.empty()) {
    auto read_buffer = mgr->read_buffer();
    const auto* ptr = data.data();
    const auto size = std::min(data.size(), read_buffer.size());
    std::memcpy(read_buffer.data(), ptr, size);
    data = data.subspan(size);
    ASSERT_EQ(
      mgr->handle_completion(operation::read, static_cast<int>(size), 0),
      manager_result::ok);
  }
  // After writing all data, the application should have consumed all data
  EXPECT_TRUE(
    std::equal(received.begin(), received.end(), data_buffer.begin()));
}

TEST_F(uring_stream_transport_test, partial_reads) {
  // Continuously fill the buffer of the uring_manager with the desired number
  // of bytes and trigger handling
  while (!data.empty()) {
    auto read_buffer = mgr->read_buffer();
    const auto* ptr = data.data();
    const auto size = std::min(data.size(),
                               (dummy_application::min_read_size / 2));
    std::memcpy(read_buffer.data(), ptr, size);
    data = data.subspan(size);
    ASSERT_EQ(
      mgr->handle_completion(operation::read, static_cast<int>(size), 0),
      manager_result::ok);
  }
  // After writing all data, the application should have consumed all data
  EXPECT_TRUE(
    std::equal(received.begin(), received.end(), data_buffer.begin()));
}

TEST_F(uring_stream_transport_test, prepares_data_to_write) {
  static constexpr std::size_t max_retries = 20;
  size_t received = 0;
  util::byte_buffer buf;

  for (std::size_t i = 0; i < max_retries; ++i) {
    auto& write_queue = mgr->write_queue();
    const auto num_bytes_this_try = std::accumulate(
      write_queue.begin(),
      write_queue.end(),
      std::size_t{0},
      [](std::size_t sum, const auto& buf) { return sum + buf.size(); });
    received += num_bytes_this_try;
    const auto res
      = mgr->handle_completion(operation::write, num_bytes_this_try, 0);
    ASSERT_NE(res, manager_result::error);
    ASSERT_NE(res, manager_result::temporary_error);
    if (res == manager_result::done) {
      break;
    }
  }
  EXPECT_EQ(received, data_buffer.size());
  EXPECT_TRUE(std::equal(buf.begin(), buf.end(), data_buffer.begin()));
}

TEST_F(uring_stream_transport_test, disconnect) {
  EXPECT_EQ(mgr->handle_completion(operation::read, 0, 0),
            manager_result::done);
}

TEST_F(uring_stream_transport_test, timeout_handling) {
  ASSERT_EQ(mgr->handle_timeout(42), manager_result::ok);
  EXPECT_EQ(last_timeout_id, 42);
}

TEST_F(uring_stream_transport_test, failed_read_reports_its_error) {
  EXPECT_EQ(mgr->handle_completion(operation::read, -ECONNRESET, 0),
            manager_result::error);
  EXPECT_EQ(mgr->close_reason(), std::errc::connection_reset);
}

#endif

// -- Close reasons with a real multiplexer ------------------------------------

namespace {

constexpr std::byte fail_marker{0xFF};
constexpr std::byte error_marker{0xFE};

const auto custom_reason = std::make_error_code(std::errc::protocol_error);

/// What happened to a closing_app. Owned by the test, as it outlives the app.
struct close_state {
  std::error_code init_error;           ///< Returned by init if set
  bool shutdown_in_init{false};         ///< Shuts the multiplexer down in init
  bool more_data{false};                ///< Returned by has_more_data
  std::vector<std::error_code> reasons; ///< One entry per handle_close call
  bool in_consume{false};
  bool produced_in_consume{false};
  std::size_t num_produced{0};
};

/// Echoes, and fails if the received data starts with one of the markers.
struct closing_app {
  explicit closing_app(close_state& state) : state_{state} {
    // nop
  }

  std::error_code init(auto& parent, const util::config&) {
    if (state_.shutdown_in_init) {
      parent.mpx()->shutdown();
    }
    if (state_.init_error) {
      return state_.init_error;
    }
    parent.configure_next_read(receive_policy::up_to(64));
    return {};
  }

  manager_result produce(auto&) {
    ++state_.num_produced;
    state_.produced_in_consume = state_.in_consume;
    state_.more_data = false;
    return manager_result::ok;
  }

  bool has_more_data() const noexcept { return state_.more_data; }

  manager_result consume(auto& parent, util::const_byte_span data) {
    if (data.front() == fail_marker) {
      return parent.fail(custom_reason);
    }
    if (data.front() == error_marker) {
      return manager_result::error;
    }
    state_.in_consume = true;
    parent.enqueue(data);
    state_.in_consume = false;
    return manager_result::ok;
  }

  manager_result handle_timeout(auto&, uint64_t) { return manager_result::ok; }

  void handle_close(auto&, std::error_code reason) {
    state_.reasons.push_back(reason);
  }

private:
  close_state& state_;
};

struct event_backend {
  using multiplexer_type = net::multiplexer;
  using transport
    = detail::stream_transport<detail::event_handler, closing_app>;

  static std::error_code init(multiplexer_type& mpx, const util::config& cfg) {
    return mpx.init([](net::socket, detail::multiplexer_base*)
                      -> detail::event_handler_ptr { return nullptr; },
                    cfg);
  }
};

#if defined(LIB_NET_URING)

struct uring_backend {
  using multiplexer_type = detail::uring_multiplexer;
  using transport
    = detail::stream_transport<detail::uring_manager, closing_app>;

  static std::error_code init(multiplexer_type& mpx, const util::config& cfg) {
    return mpx.init([](net::socket, multiplexer_type*)
                      -> detail::uring_manager_ptr { return nullptr; },
                    cfg);
  }
};

#endif

static_assert(closable_application<closing_app, event_backend::transport>);

template <class Backend>
struct stream_close_test : public testing::Test {
  stream_close_test() {
    util::config cfg;
    EXPECT_FALSE(cfg.add_config_entry("multiplexer.enable_tcp", false));
    EXPECT_NO_ERROR(Backend::init(mpx, cfg));
    mpx.set_thread_id(std::this_thread::get_id());
    default_num_socket_managers = mpx.num_socket_managers();
    auto [acc, port] = UNPACK_EXPRESSION(make_tcp_accept_socket(
      net::ip::v4_endpoint{net::ip::v4_address::localhost, 0}));
    acceptor = acc;
    client = UNPACK_EXPRESSION(make_connected_tcp_stream_socket(
      net::ip::v4_endpoint{net::ip::v4_address::localhost, port}));
    server = UNPACK_EXPRESSION(accept(acceptor.get()));
  }

  /// Hands the server side of the connection over to a new transport.
  void add_transport() {
    mpx.add(
      util::make_intrusive<typename Backend::transport>(server, &mpx, state),
      operation::read);
  }

  /// Polls until the predicate holds, giving the peer time to receive data
  bool poll_until(const std::function<bool()>& predicate) {
    for (int i = 0; i < 1000; ++i) {
      if (predicate()) {
        return true;
      }
      EXPECT_EQ(mpx.poll_once(false), std::error_code{});
      std::this_thread::sleep_for(1ms);
    }
    return false;
  }

  void send(std::byte first_byte) {
    const util::byte_array<4> buf{first_byte};
    ASSERT_EQ(write(client.get(), buf),
              static_cast<std::ptrdiff_t>(buf.size()));
  }

  close_state state; ///< Outlives the multiplexer, which owns the apps
  typename Backend::multiplexer_type mpx;
  std::size_t default_num_socket_managers{0};
  socket_guard<tcp_accept_socket> acceptor;
  socket_guard<tcp_stream_socket> client;
  tcp_stream_socket server; ///< Owned by the transport once it is added
};

using stream_backends = ::testing::Types<event_backend
#if defined(LIB_NET_URING)
                                         ,
                                         uring_backend
#endif
                                         >;

} // namespace

TYPED_TEST_SUITE(stream_close_test, stream_backends);

TYPED_TEST(stream_close_test, peer_close_is_info) {
  this->add_transport();
  this->client.reset();
  ASSERT_TRUE(
    this->poll_until([this] { return !this->state.reasons.empty(); }));
  EXPECT_EQ(this->state.reasons,
            std::vector<std::error_code>{error::peer_closed});
  EXPECT_EQ(this->state.reasons.front(), severity::info);
  EXPECT_EQ(this->mpx.num_socket_managers(), this->default_num_socket_managers);
}

TYPED_TEST(stream_close_test, reset_is_failure) {
  this->add_transport();
  const linger reset{.l_onoff = 1, .l_linger = 0};
  ASSERT_EQ(
    setsockopt(this->client->id, SOL_SOCKET, SO_LINGER, &reset, sizeof(reset)),
    0);
  this->client.reset();
  ASSERT_TRUE(
    this->poll_until([this] { return !this->state.reasons.empty(); }));
  ASSERT_EQ(this->state.reasons.size(), 1);
  EXPECT_EQ(this->state.reasons.front(), severity::failure);
  EXPECT_EQ(this->state.reasons.front(), std::errc::connection_reset);
}

TYPED_TEST(stream_close_test, fail_reports_the_given_reason) {
  this->add_transport();
  this->send(fail_marker);
  ASSERT_TRUE(
    this->poll_until([this] { return !this->state.reasons.empty(); }));
  EXPECT_EQ(this->state.reasons, std::vector{custom_reason});
}

TYPED_TEST(stream_close_test, error_without_reason_is_application_failed) {
  this->add_transport();
  this->send(error_marker);
  ASSERT_TRUE(
    this->poll_until([this] { return !this->state.reasons.empty(); }));
  EXPECT_EQ(this->state.reasons,
            std::vector<std::error_code>{error::application_failed});
}

TYPED_TEST(stream_close_test, no_handle_close_after_failed_init) {
  this->state.init_error = std::make_error_code(std::errc::invalid_argument);
  this->add_transport();
  EXPECT_EQ(this->mpx.num_socket_managers(), this->default_num_socket_managers);
  this->poll_until([n = 0]() mutable { return ++n > 10; });
  EXPECT_TRUE(this->state.reasons.empty());
}

TYPED_TEST(stream_close_test, handle_close_after_closing_init) {
  // The shutdown closes the transport before the application is initialized
  this->state.shutdown_in_init = true;
  this->add_transport();
  EXPECT_EQ(this->state.reasons,
            std::vector{std::make_error_code(std::errc::operation_canceled)});
}

TYPED_TEST(stream_close_test, no_produce_while_consuming) {
  this->state.more_data = true;
  this->add_transport();
  this->send(std::byte{1});
  util::byte_array<4> buf;
  ASSERT_EQ(nonblocking(this->client.get(), true), std::error_code{});
  std::ptrdiff_t num_received = 0;
  ASSERT_TRUE(this->poll_until([&] {
    num_received += std::max(read(this->client.get(), buf), std::ptrdiff_t{0});
    return num_received == 4;
  }));
  ASSERT_TRUE(
    this->poll_until([this] { return this->state.num_produced > 0; }));
  EXPECT_FALSE(this->state.produced_in_consume);
  EXPECT_TRUE(this->state.reasons.empty());
}
