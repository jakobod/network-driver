/**
 *  @author    Jakob Otto
 *  @file      v4_address.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/ip/v4_address.hpp"

#include "net/error.hpp"

#include "util/format.hpp"
#include "util/logger.hpp"

#include <charconv>
#include <format>
#include <string_view>

namespace net::ip {

bool operator==(const v4_address& lhs, const v4_address& rhs) {
  return lhs.bits() == rhs.bits();
}

bool operator!=(const v4_address& lhs, const v4_address& rhs) {
  return !(lhs == rhs);
}

std::string to_string(const v4_address& addr) {
  return std::format("{}.{}.{}.{}",
                     static_cast<std::uint8_t>(addr.bytes()[0]),
                     static_cast<std::uint8_t>(addr.bytes()[1]),
                     static_cast<std::uint8_t>(addr.bytes()[2]),
                     static_cast<std::uint8_t>(addr.bytes()[3]));
}

std::expected<v4_address, std::error_code>
parse_v4_address(std::string_view str) noexcept {
  v4_address::octet_array bytes;
  const auto parts = util::split(str, '.');
  if (parts.size() != bytes.size()) {
    return std::unexpected{error::invalid_octet_count};
  }
  auto it = bytes.begin();
  for (const auto& part : parts) {
    std::uint8_t value = 0;
    if (util::parse(part, value)) {
      *it++ = std::byte{value};
    } else {
      LOG_ERROR("Failed to parse octet '", part, "'");
      return std::unexpected{error::invalid_octet};
    }
  }
  return v4_address{bytes};
}

} // namespace net::ip
