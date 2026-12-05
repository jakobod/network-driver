/**
 *  @author    Jakob Otto
 *  @file      error.hpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#pragma once

#include <system_error>

namespace net {

/// @brief Errors of this library that have no equivalent in std::errc.
/// Converts implicitly to std::error_code.
enum class error : int {
  /// The multiplexer was already initialized.
  already_initialized = 1,
  /// An IPv4 address does not consist of exactly four octets.
  invalid_octet_count,
  /// An octet of an IPv4 address is not a number between 0 and 255.
  invalid_octet,
  /// An endpoint does not consist of an address and a port.
  invalid_endpoint,
  /// The port of an endpoint is not a number between 0 and 65535.
  invalid_port,
  /// An OpenSSL operation failed.
  /// Reserved for the TLS transport, which is planned to return; keep it
  /// although nothing uses it yet.
  openssl_error,
  /// The peer closed the connection.
  peer_closed,
  /// The application closed the connection.
  closed_by_application,
  /// The application failed without giving a reason.
  application_failed,
  /// An operation could not be submitted to io_uring.
  submission_failed,
  /// The command pipe of the multiplexer failed.
  internal_pipe_error,
};

/// @brief Returns the category of the errors in net::error.
/// @return The category, which is the same object for every call.
const std::error_category& error_category() noexcept;

/// @relates error
/// @brief Converts a net::error to a std::error_code.
/// @param err The error to convert.
/// @return The error code with net::error_category().
std::error_code make_error_code(error err) noexcept;

} // namespace net

/// @brief Enables the implicit conversion from net::error to std::error_code.
template <>
struct std::is_error_code_enum<net::error> : std::true_type {};
