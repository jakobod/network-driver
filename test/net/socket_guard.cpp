/**
 *  @author    Jakob Otto
 *  @file      socket_guard.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/socket_guard.hpp"
#include "net/socket/stream_socket.hpp"

#include "util/byte_array.hpp"
#include "util/error_or.hpp"

#include "net_test.hpp"

using namespace net;

namespace {

struct socket_guard_test : public testing::Test {
  socket_guard_test()
    : sockets{stream_socket{invalid_socket_id},
              stream_socket{invalid_socket_id}} {
    sockets = UNPACK_EXPRESSION(make_stream_socket_pair());
  }

  stream_socket_pair sockets;
};

} // namespace

TEST_F(socket_guard_test, close) {
  {
    // Should close the socket after leaving the scope
    auto guard = make_socket_guard(sockets.first);
  }
  util::byte_array<1> data;
  EXPECT_LT(write(sockets.first, data), 0);
  EXPECT_EQ(read(sockets.second, data), 0);
}

TEST_F(socket_guard_test, release) {
  {
    // Should close the socket after leaving the scope
    auto guard = make_socket_guard(sockets.first);
    auto sock = guard.release();
    EXPECT_EQ(sock, sockets.first);
  }
  util::byte_array<1> data;
  EXPECT_EQ(write(sockets.first, data), 1);
  EXPECT_EQ(read(sockets.second, data), 1);
  close(sockets.first);
  close(sockets.second);
}

TEST_F(socket_guard_test, move_assignment) {
  auto guard = make_socket_guard(sockets.first);
  auto other = make_socket_guard(sockets.second);
  guard = std::move(other);
  EXPECT_EQ(guard.get(), sockets.second);
  EXPECT_EQ(other.get(), invalid_socket);
  // The previously managed socket must have been closed
  util::byte_array<1> data;
  EXPECT_EQ(read(guard.get(), data), 0);
}
