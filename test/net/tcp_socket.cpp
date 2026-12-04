/**
 *  @author    Jakob Otto
 *  @file      tcp_socket.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/ip/v4_address.hpp"
#include "net/ip/v4_endpoint.hpp"
#include "net/socket/tcp_accept_socket.hpp"
#include "net/socket/tcp_stream_socket.hpp"

#include "util/error.hpp"
#include "util/error_or.hpp"

#include "net_test.hpp"

using namespace net;
using namespace net::ip;

TEST(tcp_socket_test, accept) {
  auto acc_pair
    = UNPACK_EXPRESSION(make_tcp_accept_socket({v4_address::localhost, 0}));
  // Connect to the accept socket
  const v4_endpoint ep{v4_address::localhost, acc_pair.second};
  auto sock = UNPACK_EXPRESSION(make_connected_tcp_stream_socket(ep));
  ASSERT_NE(sock, invalid_socket);
  // Accept the connection
  auto accepted = accept(acc_pair.first);
  EXPECT_NE(accepted, invalid_socket);
  // Check functionality
  util::byte_array<10> data;
  EXPECT_EQ(write(sock, data), data.size());
  EXPECT_EQ(read(accepted, data), data.size());
}

TEST(tcp_socket_test, rebind_after_restart) {
  auto [acceptor, port]
    = UNPACK_EXPRESSION(make_tcp_accept_socket({v4_address::localhost, 0}));
  const v4_endpoint ep{v4_address::localhost, port};
  auto client = UNPACK_EXPRESSION(make_connected_tcp_stream_socket(ep));
  // The server closes first, leaving its side of the connection in TIME_WAIT
  close(accept(acceptor));
  util::byte_array<1> data;
  EXPECT_EQ(read(client, data), 0);
  close(client);
  close(acceptor);
  auto res = make_tcp_accept_socket(ep);
  ASSERT_EQ(util::get_error(res), nullptr);
  close(std::get<acceptor_pair>(res).first);
}
