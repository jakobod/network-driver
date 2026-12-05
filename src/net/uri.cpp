/**
 *  @author    Jakob Otto
 *  @file      uri.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/uri.hpp"

#include "net/error.hpp"

#include "util/assert.hpp"
#include "util/format.hpp"

namespace {

std::string_view extract_parts(std::vector<std::string_view>& dst,
                               std::string_view source,
                               auto delim) noexcept {
  dst = util::split(source, delim);
  const auto remainder = std::move(dst.front());
  dst.erase(dst.begin());
  return remainder;
}

} // namespace

namespace net {

uri::uri(std::string uri_string) noexcept : original_{std::move(uri_string)} {
  // nop
}

std::expected<uri, std::error_code> uri::make(std::string uri_string) {
  uri result{std::move(uri_string)};
  if (const auto err = result.parse()) {
    return std::unexpected{err};
  }
  return result;
}

// The other URI is valid, so parsing its string can't fail
uri::uri(const uri& other) : original_{other.original_} {
  [[maybe_unused]] const auto err = parse();
  ASSERT(!err);
}

uri& uri::operator=(const uri& other) {
  if (this != &other) {
    original_ = other.original_;
    [[maybe_unused]] const auto err = parse();
    ASSERT(!err);
  }
  return *this;
}

std::error_code uri::parse() {
  static constexpr std::string_view delimiter{"://"};
  // Get the (optional) scheme of the uri removing the slashes
  std::string_view remainder{original_};
  scheme_ = {};
  if (const auto pos = remainder.find(delimiter);
      pos != std::string_view::npos) {
    scheme_ = remainder.substr(0, pos);
    remainder.remove_prefix(pos + delimiter.size());
  }
  const auto fragments_remainder = extract_parts(fragments_, remainder, '#');
  const auto queries_remainder
    = extract_parts(queries_, fragments_remainder, '?');
  const auto auth = extract_parts(path_, queries_remainder, '/');

  // Parse the authority
  auto maybe_auth = net::ip::parse_v4_endpoint(auth);
  if (!maybe_auth) {
    return maybe_auth.error();
  }
  auth_ = *maybe_auth;
  return {};
}

std::string_view to_string(const uri& uri) noexcept {
  return uri.original();
}

} // namespace net
