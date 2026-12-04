/**
 *  @author    Jakob Otto
 *  @file      udp_datagram_socket.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/socket/udp_datagram_socket.hpp"
#include "net/socket_guard.hpp"

#include "net/ip/v4_address.hpp"
#include "net/ip/v4_endpoint.hpp"

#include "util/byte_array.hpp"
#include "util/error.hpp"
#include "util/error_or.hpp"

#include "net_test.hpp"

#include <algorithm>
#include <cstddef>

using namespace net;
using namespace net::ip;

namespace {

constexpr const v4_address localhost{util::make_byte_array(127, 0, 0, 1)};

struct udp_datagram_socket_test : public testing::Test {
  udp_datagram_socket_test() {
    std::uint8_t i = 0;
    for (auto& v : data) {
      v = std::byte{i++};
    }
  }

  util::byte_array<1024> data;
};

} // namespace

TEST_F(udp_datagram_socket_test, write) {
  // Create send socket
  auto [send_sock, send_port] = UNPACK_EXPRESSION(make_udp_datagram_socket(0));
  auto send_guard = net::make_socket_guard(send_sock);
  ASSERT_TRUE(nonblocking(send_sock, true));
  const v4_endpoint src_ep{localhost, send_port};
  // Create send socket
  auto [recv_sock, recv_port] = UNPACK_EXPRESSION(make_udp_datagram_socket(0));
  auto recv_guard = net::make_socket_guard(recv_sock);
  const v4_endpoint dst_ep{localhost, recv_port};
  // Write the testdata
  ASSERT_EQ(data.size(), write(send_sock, data, dst_ep));
  // receive and check the testdata
  util::byte_array<1024> recv_buffer;
  auto [ep, res] = read(recv_sock, recv_buffer);
  ASSERT_EQ(recv_buffer.size(), res);
  ASSERT_TRUE(std::equal(recv_buffer.begin(), recv_buffer.end(), data.begin()));
  EXPECT_EQ(ep, src_ep);
}

TEST_F(udp_datagram_socket_test, binds_to_requested_port) {
  std::uint16_t free_port = 0;
  {
    auto [sock, port] = UNPACK_EXPRESSION(make_udp_datagram_socket(0));
    auto guard = net::make_socket_guard(sock);
    free_port = port;
  }
  auto [sock, port] = UNPACK_EXPRESSION(make_udp_datagram_socket(free_port));
  auto guard = net::make_socket_guard(sock);
  EXPECT_EQ(port, free_port);
}
