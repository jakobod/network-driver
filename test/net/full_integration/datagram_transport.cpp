/**
 *  @author    Jakob Otto
 *  @file      datagram_transport.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/detail/datagram_transport.hpp"
#include "net/detail/datagram_dispatcher.hpp"
#if defined(LIB_NET_URING)
#  include "net/detail/uring_manager.hpp"
#  include "net/detail/uring_multiplexer.hpp"
#endif

#include "net/multiplexer.hpp"

#include "net/ip/v4_address.hpp"
#include "net/ip/v4_endpoint.hpp"

#include "net/error.hpp"
#include "net/manager_result.hpp"
#include "net/socket/udp_datagram_socket.hpp"
#include "net/socket_guard.hpp"

#include "util/config.hpp"
#include "util/intrusive_ptr.hpp"

#include "net_test.hpp"

#include <cerrno>
#include <mutex>
#include <sys/socket.h>
#include <sys/time.h>
#include <system_error>
#include <vector>

using namespace net;
using namespace net::ip;

namespace {

constexpr std::byte reject_marker{0xFF};
constexpr std::byte oversized_reply_marker{0xFE};

/// The close reasons of all peers, written by the multiplexer thread.
class close_log {
public:
  void add(std::error_code reason) {
    std::scoped_lock guard{mtx_};
    reasons_.push_back(reason);
  }

  std::vector<std::error_code> reasons() const {
    std::scoped_lock guard{mtx_};
    return reasons_;
  }

private:
  mutable std::mutex mtx_;
  std::vector<std::error_code> reasons_;
};

/// Mirrors everything, except for datagrams starting with one of the markers
struct datagram_mirror_application {
  explicit datagram_mirror_application(close_log& log) : log_{&log} {
    // nop
  }

  std::error_code init(auto&, const util::config&) { return {}; }

  manager_result produce(auto&) { return manager_result::ok; }

  bool has_more_data() const noexcept { return false; }

  manager_result consume(auto& parent, util::const_byte_span data) {
    if (!data.empty() && (data.front() == reject_marker)) {
      return manager_result::error;
    }
    if (!data.empty() && (data.front() == oversized_reply_marker)) {
      // Can never be sent, exceeds the maximum size of a UDP datagram
      parent.enqueue(util::byte_buffer(70'000));
      return manager_result::ok;
    }
    parent.enqueue(data);
    return manager_result::ok;
  }

  manager_result handle_timeout(auto&, uint64_t) { return manager_result::ok; }

  void handle_close(auto&, std::error_code reason) { log_->add(reason); }

private:
  close_log* log_;
};

using datagram_mirror
  = detail::datagram_dispatcher<datagram_mirror_application>;

struct udp_client {
  udp_client() {
    socket = UNPACK_EXPRESSION(make_udp_datagram_socket(0)).first;
    const timeval timeout{.tv_sec = 1, .tv_usec = 0};
    EXPECT_EQ(setsockopt(
                socket->id, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)),
              0);
  }

  void send(const util::byte_buffer& data, v4_endpoint server) {
    EXPECT_EQ(write(*socket, data, server),
              static_cast<std::ptrdiff_t>(data.size()));
  }

  /// Returns the received datagram, empty if nothing was received in time
  util::byte_buffer receive() {
    util::byte_buffer buf(2048);
    auto res = read(*socket, buf).second;
    while ((res < 0) && (errno == EINTR)) {
      res = read(*socket, buf).second; // Interrupted, e.g., by io_uring
    }
    buf.resize(res > 0 ? res : 0);
    return buf;
  }

  socket_guard<udp_datagram_socket> socket;
};

// -- Backends -----------------------------------------------------------------

struct datagram_event_backend {
  static detail::multiplexer_base_ptr make_mpx(const util::config& cfg) {
    auto factory = [](net::socket,
                      detail::multiplexer_base*) -> detail::event_handler_ptr {
      return nullptr;
    };
    return UNPACK_EXPRESSION(net::make_multiplexer(std::move(factory), cfg));
  }

  using transport = detail::event_datagram_transport<datagram_mirror>;
};

#if defined(LIB_NET_URING)

struct datagram_uring_backend {
  static detail::multiplexer_base_ptr make_mpx(const util::config& cfg) {
    auto factory = [](net::socket,
                      detail::uring_multiplexer*) -> detail::uring_manager_ptr {
      return nullptr;
    };
    return UNPACK_EXPRESSION(
      detail::make_uring_multiplexer(std::move(factory), cfg));
  }

  using transport = detail::uring_datagram_transport<datagram_mirror>;
};

#endif

// -- Test fixture -------------------------------------------------------------

template <typename Backend>
struct datagram_transport_full_integration : public testing::Test {
  void SetUp() override {
    ASSERT_FALSE(cfg.add_config_entry("multiplexer.enable_tcp", false));
    mpx = Backend::make_mpx(cfg);
    auto [sock, port] = UNPACK_EXPRESSION(make_udp_datagram_socket(0));
    server = v4_endpoint{v4_address::localhost, port};
    mpx->add(util::make_intrusive<typename Backend::transport>(
               sock,
               mpx.get(),
               [this] { return datagram_mirror_application{closes}; }),
             operation::read);
    mpx->start();
  }

  void TearDown() override {
    mpx->shutdown();
    mpx->join();
  }

  util::config cfg;
  close_log closes;
  detail::multiplexer_base_ptr mpx;
  v4_endpoint server;
  udp_client alice;
  udp_client bob;
};

using datagram_backends = ::testing::Types<datagram_event_backend
#if defined(LIB_NET_URING)
                                           ,
                                           datagram_uring_backend
#endif
                                           >;

} // namespace

TYPED_TEST_SUITE(datagram_transport_full_integration, datagram_backends);

TYPED_TEST(datagram_transport_full_integration, mirrors_to_each_peer) {
  const util::byte_buffer from_alice(600, std::byte{1});
  const util::byte_buffer from_bob(300, std::byte{2});
  for (int i = 0; i < 3; ++i) {
    this->alice.send(from_alice, this->server);
    this->bob.send(from_bob, this->server);
    ASSERT_EQ(this->alice.receive(), from_alice);
    ASSERT_EQ(this->bob.receive(), from_bob);
  }
}

TYPED_TEST(datagram_transport_full_integration, failing_peer_is_isolated) {
  const util::byte_buffer data(100, std::byte{1});
  this->alice.send(data, this->server);
  ASSERT_EQ(this->alice.receive(), data);
  // The application handling bob fails, alice must not be affected
  this->bob.send(util::byte_buffer(10, reject_marker), this->server);
  this->alice.send(data, this->server);
  EXPECT_EQ(this->alice.receive(), data);
  // Bob can start over
  this->bob.send(data, this->server);
  EXPECT_EQ(this->bob.receive(), data);
}

TYPED_TEST(datagram_transport_full_integration, undeliverable_is_dropped) {
  const util::byte_buffer data(100, std::byte{1});
  this->bob.send(util::byte_buffer(10, oversized_reply_marker), this->server);
  this->alice.send(data, this->server);
  EXPECT_EQ(this->alice.receive(), data);
}

TYPED_TEST(datagram_transport_full_integration, peers_get_their_close_reason) {
  const util::byte_buffer data(100, std::byte{1});
  this->alice.send(data, this->server);
  ASSERT_EQ(this->alice.receive(), data);
  this->bob.send(util::byte_buffer(10, reject_marker), this->server);
  ASSERT_TRUE(
    test::wait_for([this] { return this->closes.reasons().size() == 1; }));
  EXPECT_EQ(this->closes.reasons(),
            std::vector<std::error_code>{error::application_failed});
  // Shutting down closes the socket, and with it alice
  this->mpx->shutdown();
  this->mpx->join();
  EXPECT_EQ(this->closes.reasons(),
            (std::vector<std::error_code>{error::application_failed,
                                          std::make_error_code(
                                            std::errc::operation_canceled)}));
}
