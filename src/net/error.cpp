/**
 *  @author    Jakob Otto
 *  @file      error.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/error.hpp"

#include <string>

namespace {

class category : public std::error_category {
public:
  const char* name() const noexcept override { return "net"; }

  std::string message(int value) const override {
    switch (static_cast<net::error>(value)) {
      case net::error::already_initialized:
        return "The multiplexer is already initialized";
      case net::error::invalid_octet_count:
        return "Parsing to v4_address failed: needs exactly 4 octets";
      case net::error::invalid_octet:
        return "Parsing to v4_address failed: failed to parse octet";
      case net::error::invalid_endpoint:
        return "Parsing to v4_endpoint failed: needs address and port, "
               "separated by ':'";
      case net::error::invalid_port:
        return "The port is not a number between 0 and 65535";
      case net::error::openssl_error:
        return "OpenSSL operation failed";
    }
    return "Unknown error";
  }
};

} // namespace

namespace net {

const std::error_category& error_category() noexcept {
  static const category instance;
  return instance;
}

std::error_code make_error_code(error err) noexcept {
  return {static_cast<int>(err), error_category()};
}

} // namespace net
