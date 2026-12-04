/**
 *  @author    Jakob Otto
 *  @file      uri.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/uri.hpp"

#include "util/error.hpp"
#include "util/error_or.hpp"
#include "util/exception.hpp"
#include "util/format.hpp"

#include <ranges>
#include <sstream>

namespace {

std::string_view extract_parts(std::vector<std::string_view>& dst,
                               std::string_view source, auto delim) noexcept {
  dst = util::split(source, delim);
  const auto remainder = std::move(dst.front());
  dst.erase(dst.begin());
  return remainder;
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
  if (auto err = util::get_error(maybe_auth)) {
    throw util::exception{std::move(*err)};
  }
  auth_ = std::move(std::get<ip::v4_endpoint>(maybe_auth));
}

std::string_view to_string(const uri& uri) noexcept {
  return uri.original();
}

} // namespace net
