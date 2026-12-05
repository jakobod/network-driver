/**
 *  @author    Jakob Otto
 *  @file      uri.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/uri.hpp"

#include "net/error.hpp"

#include "util/format.hpp"

#include <format>
#include <ranges>
#include <sstream>
#include <stdexcept>

namespace {

std::string_view extract_parts(std::vector<std::string_view>& dst,
                               std::string_view source, auto delim) noexcept {
  dst = util::split(source, delim);
  const auto remainder = std::move(dst.front());
  dst.erase(dst.begin());
  return remainder;
}

/// Adds the octet that failed to parse, which the error code can't express
std::string describe(std::error_code err, std::string_view auth) {
  auto text = err.message();
  if (err == net::error::invalid_octet) {
    for (const auto octet : util::split(util::split(auth, ':').front(), '.')) {
      if (std::uint8_t value = 0; !util::parse(octet, value)) {
        return std::format("{} '{}'", text, octet);
      }
    }
  }
  return text;
}

} // namespace

namespace net {

uri::uri(std::string uri_string) : original_{std::move(uri_string)} {
  parse();
}

uri::uri(const uri& other) : uri{other.original_} {
  // nop
}

uri& uri::operator=(const uri& other) {
  original_ = other.original_;
  parse();
  return *this;
}

void uri::parse() {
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
  const auto queries_remainder = extract_parts(queries_, fragments_remainder,
                                               '?');
  const auto auth = extract_parts(path_, queries_remainder, '/');

  // Parse the authority
  auto maybe_auth = net::ip::parse_v4_endpoint(auth);
  if (!maybe_auth) {
    throw std::runtime_error{describe(maybe_auth.error(), auth)};
  }
  auth_ = *maybe_auth;
}

std::string_view to_string(const uri& uri) noexcept {
  return uri.original();
}

} // namespace net
