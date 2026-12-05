/**
 *  @author    Jakob Otto
 *  @file      error.hpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#pragma once

#include <system_error>

namespace util {

/// @brief Errors of the util module that have no equivalent in std::errc.
/// Converts implicitly to std::error_code.
enum class error : int {
  /// A line of a configuration file is not of the form `key = value` or a
  /// value is out of range. The failing line is logged.
  config_syntax_error = 1,
  /// A scope of a configuration file is opened with '{' but never closed.
  unclosed_scope,
  /// A configuration file closes a scope with '}' that was never opened.
  unexpected_scope_end,
  /// A key occurs more than once in a configuration.
  duplicate_key,
  /// A configuration has no entry for a key.
  missing_key,
  /// A configuration entry exists, but has another type than requested.
  wrong_type,
  /// A command line contains an option that is not registered.
  unknown_option,
  /// A command line option that needs a value is given without one.
  missing_option_value,
  /// A command line option value can't be converted to the requested type.
  invalid_option_value,
};

/// @brief Returns the category of the errors in util::error.
/// @return The category, which is the same object for every call.
const std::error_category& error_category() noexcept;

/// @relates error
/// @brief Converts a util::error to a std::error_code.
/// @param err The error to convert.
/// @return The error code with util::error_category().
std::error_code make_error_code(error err) noexcept;

} // namespace util

/// @brief Enables the implicit conversion from util::error to std::error_code.
template <>
struct std::is_error_code_enum<util::error> : std::true_type {};
