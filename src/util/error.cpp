/**
 *  @author    Jakob Otto
 *  @file      error.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "util/error.hpp"

#include <string>

namespace {

class category : public std::error_category {
public:
  const char* name() const noexcept override { return "util"; }

  std::string message(int value) const override {
    switch (static_cast<util::error>(value)) {
      case util::error::config_syntax_error:
        return "The configuration has a syntax error";
      case util::error::unclosed_scope:
        return "A scope of the configuration is never closed";
      case util::error::unexpected_scope_end:
        return "The configuration closes a scope that was never opened";
      case util::error::duplicate_key:
        return "The configuration contains a key more than once";
      case util::error::missing_key:
        return "The configuration has no entry for the key";
      case util::error::wrong_type:
        return "The configuration entry has another type than requested";
      case util::error::unknown_option:
        return "Unknown command line option";
      case util::error::missing_option_value:
        return "The command line option needs a value";
      case util::error::invalid_option_value:
        return "The value of the command line option is invalid";
    }
    return "Unknown error";
  }
};

} // namespace

namespace util {

const std::error_category& error_category() noexcept {
  static const category instance;
  return instance;
}

std::error_code make_error_code(error err) noexcept {
  return {static_cast<int>(err), error_category()};
}

} // namespace util
