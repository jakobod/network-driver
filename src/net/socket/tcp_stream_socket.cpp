/**
 *  @author    Jakob Otto
 *  @file      tcp_stream_socket.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/socket/tcp_stream_socket.hpp"

#include "net/ip/v4_endpoint.hpp"
#include "net/socket_guard.hpp"

#include "util/logger.hpp"

#include <cerrno>
#include <netinet/tcp.h>

namespace net {

std::expected<tcp_stream_socket, std::error_code>
make_connected_tcp_stream_socket(const ip::v4_endpoint& ep) {
  if (ep.port() == 0) {
    LOG_ERROR("port may not be zero");
    return std::unexpected{std::make_error_code(std::errc::invalid_argument)};
  }
  const tcp_stream_socket sock{::socket(AF_INET, SOCK_STREAM, 0)};
  if (sock == invalid_socket) {
    const std::error_code err{errno, std::system_category()};
    LOG_ERROR("Failed to create socket: ", err.message());
    return std::unexpected{err};
  }
  LOG_DEBUG("Created new socket with ", NET_ARG2("id", sock.id));
  auto guard = make_socket_guard(sock);
  auto servaddr = to_sockaddr_in(ep);
  LOG_DEBUG("Connecting with ",
            NET_ARG2("socket", sock.id),
            " to ",
            NET_ARG2("endpoint", to_string(ep)));
  if (::connect(
        sock.id, reinterpret_cast<sockaddr*>(&servaddr), sizeof(sockaddr_in))
      != 0) {
    const std::error_code err{errno, std::system_category()};
    LOG_ERROR("Failed to connect: ", err.message());
    return std::unexpected{err};
  }
  return guard.release();
}

std::error_code nodelay(tcp_stream_socket hdl, bool new_value) {
  LOG_DEBUG("nodelay on ",
            NET_ARG2("tcp_stream_socket", hdl.id),
            ", ",
            NET_ARG(new_value));
  int flag = new_value ? 1 : 0;
  const auto res = setsockopt(hdl.id,
                              IPPROTO_TCP,
                              TCP_NODELAY,
                              reinterpret_cast<const void*>(&flag),
                              static_cast<int>(sizeof(flag)));
  if (res != 0) {
    return {errno, std::system_category()};
  }
  return {};
}

} // namespace net
