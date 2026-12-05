/**
 *  @author    Jakob Otto
 *  @file      severity.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/severity.hpp"

#include "net/error.hpp"

#include <string>

namespace {

net::severity classify(const std::error_code& code) noexcept {
  if ((code == net::error::peer_closed)
      || (code == net::error::closed_by_application)) {
    return net::severity::info;
  }
  // The generic condition makes system and generic codes compare equal
  const auto cond = code.default_error_condition();
  if (cond == std::errc::operation_canceled) {
    return net::severity::info;
  }
  if ((cond == std::errc::too_many_files_open)
      || (cond == std::errc::too_many_files_open_in_system)
      || (cond == std::errc::no_buffer_space)
      || (cond == std::errc::not_enough_memory)) {
    return net::severity::warning;
  }
  return net::severity::failure;
}

class category : public std::error_category {
public:
  const char* name() const noexcept override { return "severity"; }

  std::string message(int value) const override {
    switch (static_cast<net::severity>(value)) {
      case net::severity::info:
        return "info";
      case net::severity::warning:
        return "warning";
      case net::severity::failure:
        return "failure";
    }
    return "Unknown severity";
  }

  bool equivalent(const std::error_code& code,
                  int value) const noexcept override {
    return code && (static_cast<int>(classify(code)) == value);
  }
};

} // namespace

namespace net {

const std::error_category& severity_category() noexcept {
  static const category instance;
  return instance;
}

std::error_condition make_error_condition(severity sev) noexcept {
  return {static_cast<int>(sev), severity_category()};
}

} // namespace net
