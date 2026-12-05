/**
 *  @author    Jakob Otto
 *  @file      tcp_accept_socket.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/socket/tcp_accept_socket.hpp"

#include "net/ip/v4_address.hpp"
#include "net/ip/v4_endpoint.hpp"

#include "net/socket/tcp_stream_socket.hpp"
#include "net/socket_guard.hpp"

#include "util/logger.hpp"

#include <cerrno>
#include <utility>

namespace net {

std::error_code listen(tcp_accept_socket sock, int conn_backlog) {
  LOG_DEBUG(
    "listen on ", NET_ARG2("socket", sock.id), ", ", NET_ARG(conn_backlog));
  if (::listen(sock.id, conn_backlog) != 0) {
    const std::error_code err{errno, std::system_category()};
    LOG_ERROR("failed to set socket ", sock.id, " to listen: ", err.message());
    return err;
  }
  return {};
}

std::expected<tcp_stream_socket, std::error_code>
accept(tcp_accept_socket sock) {
  LOG_DEBUG("accept on ", NET_ARG2("socket", sock.id));
  sockaddr_in cli = {};
  socklen_t len = sizeof(sockaddr_in);
  const auto res = ::accept(sock.id, reinterpret_cast<sockaddr*>(&cli), &len);
  if (res == invalid_socket_id) {
    return std::unexpected{std::error_code{errno, std::system_category()}};
  }
  return tcp_stream_socket{res};
}

std::expected<acceptor_pair, std::error_code>
make_tcp_accept_socket(const ip::v4_endpoint& ep, const int conn_backlog) {
  LOG_DEBUG("Creating tcp_accept_socket for ",
            NET_ARG2("endpoint", to_string(ep)),
            ", ",
            NET_ARG(conn_backlog));
  const tcp_accept_socket sock{::socket(AF_INET, SOCK_STREAM, 0)};
  if (sock == invalid_socket) {
    const std::error_code err{errno, std::system_category()};
    LOG_ERROR("Failed to create socket: ", err.message());
    return std::unexpected{err};
  }
  auto guard = make_socket_guard(sock);
  // Allows for restarting while old connections are still in TIME_WAIT
  if (auto err = reuseaddr(sock, true)) {
    LOG_ERROR("Failed to set reuseaddr: ", err.message());
    return std::unexpected{err};
  }
  if (auto err = bind(sock, ep)) {
    return std::unexpected{err};
  }
  if (auto err = listen(sock, conn_backlog)) {
    return std::unexpected{err};
  }
  auto res = port_of(*guard);
  if (!res) {
    return std::unexpected{res.error()};
  }
  LOG_DEBUG("New socket with ", NET_ARG2("id", guard->id));
  return std::make_pair(guard.release(), *res);
}

} // namespace net
