/**
 *  @author    Jakob Otto
 *  @file      multiplexer.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net_test.hpp"

#include "net/detail/manager_base.hpp"
#include "net/detail/stream_transport.hpp"
#if defined(LIB_NET_URING)
#  include "net/detail/uring_manager.hpp"
#  include "net/detail/uring_multiplexer.hpp"
#endif

#include "net/multiplexer.hpp"

#include "net/ip/v4_address.hpp"
#include "net/ip/v4_endpoint.hpp"

#include "net/manager_result.hpp"
#include "net/socket/stream_socket.hpp"
#include "net/socket/tcp_stream_socket.hpp"
#include "net/socket_guard.hpp"

#include "util/byte_literals.hpp"
#include "util/config.hpp"
#include "util/error.hpp"
#include "util/error_or.hpp"
#include "util/intrusive_ptr.hpp"

#include <chrono>
#include <memory>
#include <thread>
#include <tuple>

using namespace net;
using namespace net::ip;
using namespace util::byte_literals;
using namespace std::chrono_literals;

namespace {

struct mirror_application {
  static constexpr std::size_t max_read_size = 8_KB;

  util::error init(auto& parent, const util::config&) {
    parent.configure_next_read(receive_policy::up_to(max_read_size));
    return util::none;
  }

  manager_result produce(auto&) { return manager_result::ok; }

  bool has_more_data() const noexcept { return false; }

  manager_result consume(auto& parent, util::const_byte_span data) {
    // Reply in two parts, to have multiple buffers enqueued at once
    parent.enqueue(data.first(data.size() / 2));
    parent.enqueue(data.subspan(data.size() / 2));
    parent.configure_next_read(receive_policy::up_to(max_read_size));
    return manager_result::ok;
  }

  manager_result handle_timeout(auto&, uint64_t) { return manager_result::ok; }
};

// -- Test fixture -------------------------------------------------------------

template <typename FactoryCreator>
struct stream_transport_full_integration : public testing::Test {
  stream_transport_full_integration() {
    for (std::size_t i = 0; i < data.size(); ++i) {
      data[i] = static_cast<std::byte>(i);
    }
    FactoryCreator::create_multiplexer(cfg, mpx, default_num_socket_managers);
  }

  void SetUp() override {
    mpx->start();
    socket = connect_to_mpx();
    const auto res = test::wait_for([this] {
      return mpx->num_socket_managers() >= (default_num_socket_managers + 1);
    });
    ASSERT_TRUE(res);
    ASSERT_TRUE(nonblocking(*socket, true));
  }

  void TearDown() override {
    mpx->shutdown();
    mpx->join();
  }

  tcp_stream_socket connect_to_mpx() {
    auto sock = UNPACK_EXPRESSION(make_connected_tcp_stream_socket(
      v4_endpoint{v4_address::localhost, mpx->port()}));
    return sock;
  }

  detail::multiplexer_base_ptr mpx;
  net::socket_guard<tcp_stream_socket> socket;
  std::size_t default_num_socket_managers{0};
  util::config cfg;
  util::byte_array<10_KB> data;
};

} // namespace

// -- Factory creators --------------------------------------------------------

struct event_based {
  static void create_multiplexer(util::config& cfg,
                                 detail::multiplexer_base_ptr& mpx,
                                 std::size_t& num_managers) {
    auto factory
      = [](net::socket handle,
           detail::multiplexer_base* mpx) -> detail::event_handler_ptr {
      return util::make_intrusive<
        detail::event_stream_transport<mirror_application>>(
        socket_cast<stream_socket>(handle), mpx);
    };
    mpx = UNPACK_EXPRESSION(net::make_multiplexer(std::move(factory), cfg));
    num_managers = mpx->num_socket_managers();
  }
};

#if defined(LIB_NET_URING)

struct uring_based {
  static void create_multiplexer(util::config& cfg,
                                 detail::multiplexer_base_ptr& mpx,
                                 std::size_t& num_managers) {
    auto factory
      = [](net::socket handle,
           detail::uring_multiplexer* mpx) -> detail::uring_manager_ptr {
      return util::make_intrusive<
        detail::uring_stream_transport<mirror_application>>(
        socket_cast<stream_socket>(handle), mpx);
    };
    mpx = UNPACK_EXPRESSION(
      detail::make_uring_multiplexer(std::move(factory), cfg));
    num_managers = mpx->num_socket_managers();
  }
};

#endif

// -- Parameterized fixture ---------------------------------------------------

using FactoryCreators = ::testing::Types<event_based
#if defined(LIB_NET_URING)
                                         ,
                                         uring_based
#endif
                                         >;

TYPED_TEST_SUITE(stream_transport_full_integration, FactoryCreators);

TYPED_TEST(stream_transport_full_integration, mirror) {
  // Send 10kB
  {
    const auto event_res = test::write_all(*this->socket, this->data);
    ASSERT_EQ(event_res, manager_result::done);
  }
  // receive it all
  util::byte_array<10_KB> receive_buffer = {};
  {
    const auto event_res = test::read_all(*this->socket, receive_buffer);
    ASSERT_EQ(event_res, manager_result::ok);
  }
  EXPECT_EQ(this->data, receive_buffer);
}

TYPED_TEST(stream_transport_full_integration, shutdown_sends_pending_data) {
  util::byte_buffer sent(16 * 1024 * 1024);
  for (std::size_t i = 0; i < sent.size(); ++i) {
    sent[i] = static_cast<std::byte>(i % 251);
  }
  // Nothing is read while sending, i.e., the replies pile up in the transport
  ASSERT_EQ(test::write_all(*this->socket, sent), manager_result::done);
  std::this_thread::sleep_for(500ms);
  this->mpx->shutdown();

  util::byte_buffer received(sent.size());
  std::size_t num_received = 0;
  const auto deadline = std::chrono::steady_clock::now() + 10s;
  while ((num_received < received.size())
         && (std::chrono::steady_clock::now() < deadline)) {
    const auto res = read(*this->socket,
                          std::span{received}.subspan(num_received));
    if (res > 0) {
      num_received += res;
    } else if ((res == 0) || !last_socket_error_is_temporary()) {
      break;
    } else {
      std::this_thread::sleep_for(1ms);
    }
  }
  ASSERT_EQ(num_received, sent.size());
  EXPECT_TRUE(sent == received);
}
