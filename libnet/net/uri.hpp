/**
 *  @author    Jakob Otto
 *  @file      uri.hpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#pragma once

#include "net/fwd.hpp"

#include "net/ip/v4_endpoint.hpp"

#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace net {

/// @brief RFC-compliant Unified Resource Identifier (URI) implementation.
/// Parses and represents URIs with scheme, authority (endpoint), path,
/// query parameters, and fragments. Follows the standard URI syntax format.
class uri {
public:
  /// @brief Parses a URI.
  /// @param uri_string The string to construct the uri from
  /// @return The URI, or the error of the authority: net::error::invalid_octet,
  /// invalid_octet_count, invalid_endpoint or invalid_port.
  [[nodiscard]] static std::expected<uri, std::error_code>
  make(std::string uri_string);

  /// @brief Retrieves the original uri string.
  /// @return The original URI string.
  std::string_view original() const noexcept { return original_; }

  /// @brief Returns the URI scheme.
  /// @return The scheme, empty if the URI has none. The view refers to this
  /// object.
  std::string_view scheme() const noexcept { return scheme_; }

  /// @brief Returns the URI authority (endpoint).
  /// @return A const reference to the IPv4 endpoint.
  const ip::v4_endpoint& authority() const noexcept { return auth_; }

  /// @brief Returns the URI path components.
  /// @return The path components. The span refers to this object.
  std::span<const std::string> path() const noexcept { return path_; }

  /// @brief Returns the URI query parameters.
  /// @return The query parameters. The span refers to this object.
  std::span<const std::string> queries() const noexcept { return queries_; }

  /// @brief Returns the URI fragment identifiers.
  /// @return The fragment identifiers. The span refers to this object.
  std::span<const std::string> fragments() const noexcept { return fragments_; }

  /// @brief Compares two uri instances
  /// @param lhs const reference to the left hand side instance
  /// @param rhs const reference to the right hand side instance
  /// @returns true if both instances are equal, false otherwise
  friend bool operator==(const uri& lhs, const uri& rhs) noexcept = default;

  /// @brief Compares two uri instances
  /// @param lhs const reference to the left hand side instance
  /// @param rhs const reference to the right hand side instance
  /// @returns false if both instances are equal, true otherwise
  friend bool operator!=(const uri& lhs, const uri& rhs) noexcept = default;

private:
  explicit uri(std::string uri_string) noexcept;

  /// @brief Splits the original string into the parts.
  /// @return The error of the authority, if any.
  [[nodiscard]] std::error_code parse();

  std::string original_;

  // Parsed uri parts, stored as copies so that copying and moving the uri
  // can't invalidate them.
  std::string scheme_;
  ip::v4_endpoint auth_;
  std::vector<std::string> path_;
  std::vector<std::string> queries_;
  std::vector<std::string> fragments_;
};

std::string_view to_string(const uri& uri) noexcept;

} // namespace net
