/**
 *  @author    Jakob Otto
 *  @file      socket.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/socket/socket.hpp"

#include "net/operation.hpp"

#include "net/ip/v4_endpoint.hpp"

#include "util/logger.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace net {

void close(socket hdl) {
  LOG_DEBUG("closing ", NET_ARG2("socket", hdl.id));
  if (hdl != invalid_socket) {
    ::close(hdl.id);
  }
}

void shutdown(socket hdl, operation how) {
  LOG_DEBUG("shutdown ", NET_ARG2("socket", hdl.id), ", ", NET_ARG(how));
  static constexpr auto to_shutdown_flag = [](operation how) {
    switch (how) {
      case operation::read:
      case operation::accept:
        return SHUT_RD;
      case operation::write:
        return SHUT_WR;
      case operation::read_write:
      default:
        return SHUT_RDWR;
    }
  };
  if (hdl == invalid_socket) {
    return;
  }
  ::shutdown(hdl.id, to_shutdown_flag(how));
}

std::error_code bind(socket hdl, ip::v4_endpoint ep) {
  LOG_DEBUG("binding ",
            NET_ARG2("socket", hdl.id),
            " to ",
            NET_ARG2("endpoint", to_string(ep)));
  const auto sin = ip::to_sockaddr_in(ep);
  if (::bind(
        hdl.id, reinterpret_cast<const sockaddr*>(&sin), sizeof(sockaddr_in))
      != 0) {
    const std::error_code err{errno, std::system_category()};
    LOG_ERROR("Failed to bind socket: ", err.message());
    return err;
  }
  return {};
}

int last_socket_error() {
  return errno;
}

bool last_socket_error_is_temporary() {
  return is_temporary(
    std::error_code{last_socket_error(), std::system_category()});
}

bool is_temporary(std::error_code err) noexcept {
  if (err.category() != std::system_category()) {
    return false;
  }
  switch (err.value()) {
    case EAGAIN:
#if EAGAIN != EWOULDBLOCK
    case EWOULDBLOCK:
#endif
    case EINTR:
      return true;
    default:
      return false;
  }
}

std::string last_socket_error_as_string() {
  return std::strerror(errno);
}

std::error_code pending_error(socket x) noexcept {
  int err = 0;
  socklen_t len = sizeof(err);
  if (getsockopt(x.id, SOL_SOCKET, SO_ERROR, &err, &len) != 0) {
    return {errno, std::system_category()};
  }
  if (err == 0) {
    return {};
  }
  return {err, std::system_category()};
}

std::error_code nonblocking(socket hdl, bool new_value) {
  LOG_DEBUG(
    "nonblocking on ", NET_ARG2("socket", hdl.id), ", ", NET_ARG(new_value));
  auto flags = fcntl(hdl.id, F_GETFL, 0);
  if (flags == -1) {
    return {errno, std::system_category()};
  }
  flags = new_value ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK);
  if (fcntl(hdl.id, F_SETFL, flags) != 0) {
    return {errno, std::system_category()};
  }
  return {};
}

std::expected<uint16_t, std::error_code> port_of(socket x) {
  sockaddr_in sin = {};
  socklen_t len = sizeof(sockaddr_in);
  if (getsockname(x.id, reinterpret_cast<sockaddr*>(&sin), &len) == -1) {
    const std::error_code err{errno, std::system_category()};
    LOG_ERROR("Failed to get port of socket: ", err.message());
    return std::unexpected{err};
  }
  return ntohs(sin.sin_port);
}

std::error_code reuseaddr(socket sock, bool new_value) {
  LOG_DEBUG(
    "reuseaddr on ", NET_ARG2("socket", sock.id), ", ", NET_ARG(new_value));
  int on = new_value ? 1 : 0;
  const auto res = setsockopt(sock.id,
                              SOL_SOCKET,
                              SO_REUSEADDR,
                              reinterpret_cast<const void*>(&on),
                              static_cast<unsigned>(sizeof(on)));
  if (res != 0) {
    return {errno, std::system_category()};
  }
  return {};
}

} // namespace net
