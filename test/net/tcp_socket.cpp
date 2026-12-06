/**
 *  @author    Jakob Otto
 *  @file      tcp_socket.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/error.hpp"
#include "net/ip/v4_address.hpp"
#include "net/ip/v4_endpoint.hpp"
#include "net/socket/tcp_accept_socket.hpp"
#include "net/socket/tcp_stream_socket.hpp"
#include "net/socket_guard.hpp"

#include "net_test.hpp"

#include <cerrno>
#include <system_error>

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
  auto accepted = UNPACK_EXPRESSION(accept(acc_pair.first));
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
  close(UNPACK_EXPRESSION(accept(acceptor)));
  util::byte_array<1> data;
  EXPECT_EQ(read(client, data), 0);
  close(client);
  close(acceptor);
  auto res = make_tcp_accept_socket(ep);
  ASSERT_TRUE(res.has_value()) << res.error().message();
  close(res->first);
}

TEST(tcp_socket_test, reports_errno_of_failed_bind) {
  auto [acceptor, port]
    = UNPACK_EXPRESSION(make_tcp_accept_socket({v4_address::localhost, 0}));
  const socket_guard guard{acceptor};
  auto res = make_tcp_accept_socket({v4_address::localhost, port});
  ASSERT_FALSE(res.has_value());
  EXPECT_EQ(res.error(), std::errc::address_in_use);
  EXPECT_EQ(&res.error().category(), &std::system_category());
}

TEST(tcp_socket_test, reports_errno_of_failed_connect) {
  std::uint16_t closed_port = 0;
  {
    auto [acceptor, port]
      = UNPACK_EXPRESSION(make_tcp_accept_socket({v4_address::localhost, 0}));
    close(acceptor);
    closed_port = port;
  }
  auto res
    = make_connected_tcp_stream_socket({v4_address::localhost, closed_port});
  ASSERT_FALSE(res.has_value());
  EXPECT_EQ(res.error(), std::errc::connection_refused);
}

TEST(tcp_socket_test, rejects_connecting_to_port_zero) {
  auto res = make_connected_tcp_stream_socket({v4_address::localhost, 0});
  ASSERT_FALSE(res.has_value());
  EXPECT_EQ(res.error(), std::errc::invalid_argument);
}

TEST(tcp_socket_test, socket_options) {
  auto [acceptor, port]
    = UNPACK_EXPRESSION(make_tcp_accept_socket({v4_address::localhost, 0}));
  auto client = UNPACK_EXPRESSION(
    make_connected_tcp_stream_socket({v4_address::localhost, port}));
  EXPECT_EQ(nodelay(client, true), std::error_code{});
  EXPECT_EQ(keepalive(client, true), std::error_code{});
  close(client);
  // Setting an option on a closed socket reports the system error
  EXPECT_EQ(nodelay(client, true),
            std::error_code(EBADF, std::system_category()));
  close(acceptor);
}

TEST(tcp_socket_test, accept_failure) {
  const auto res = accept(tcp_accept_socket{invalid_socket_id});
  ASSERT_FALSE(res.has_value());
  EXPECT_EQ(res.error(), std::error_code(EBADF, std::system_category()));
  EXPECT_FALSE(is_temporary(res.error()));
}

TEST(tcp_socket_test, is_temporary) {
  EXPECT_TRUE(is_temporary({EAGAIN, std::system_category()}));
  EXPECT_TRUE(is_temporary({EWOULDBLOCK, std::system_category()}));
  EXPECT_TRUE(is_temporary({EINTR, std::system_category()}));
  EXPECT_FALSE(is_temporary({ECONNRESET, std::system_category()}));
  EXPECT_FALSE(is_temporary({}));
  EXPECT_FALSE(is_temporary(error::invalid_port));
}

TEST(tcp_socket_test, pending_error) {
  auto [acceptor, port]
    = UNPACK_EXPRESSION(make_tcp_accept_socket({v4_address::localhost, 0}));
  const socket_guard acceptor_guard{acceptor};
  const socket_guard client{UNPACK_EXPRESSION(
    make_connected_tcp_stream_socket({v4_address::localhost, port}))};
  EXPECT_EQ(pending_error(client.get()), std::error_code{});
  EXPECT_EQ(pending_error(net::socket{invalid_socket_id}),
            std::error_code(EBADF, std::system_category()));
}
