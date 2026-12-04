/**
 *  @author    Jakob Otto
 *  @file      format.hpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#pragma once

#include "net/fwd.hpp"

#include <array>
#include <charconv>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace util {

namespace detail {

template <class T>
std::string to_format_arg(const T& arg) {
  if constexpr (std::is_arithmetic_v<T>) {
    return std::to_string(arg);
  } else {
    return std::string{arg};
  }
}

std::string format(std::string_view form, std::span<const std::string> args);

} // namespace detail

/// @brief Formats a string using positional placeholders and arguments.
/// Supports printf-like formatting using {0}, {1}, etc. placeholders.
/// Integral types are automatically converted to strings.
/// @tparam Ts The types of arguments to format.
/// @param form The format string with {0}, {1}, ... placeholders.
/// @param args The arguments to substitute into placeholders.
/// @return The formatted string.
template <class... Ts>
std::string format(std::string_view form, const Ts&... args) {
  const std::array<std::string, sizeof...(Ts)> strings{
    detail::to_format_arg(args)...};
  return detail::format(form, strings);
}

/// @brief Splits a string by a delimiter string.
/// Separates the input string into multiple strings using the delimiter.
/// @param str The string to split.
/// @param delim The delimiter string.
/// @return A vector of substrings.
std::vector<std::string_view> split(std::string_view str,
                                    std::string_view delim);

/// @brief Splits a string by a single character delimiter.
/// Separates the input string into multiple strings using a single character.
/// @param str The string to split.
/// @param delim The character delimiter.
/// @return A vector of substrings.
std::vector<std::string_view> split(std::string_view str, const char delim);

/// @brief Joins multiple strings with a delimiter.
/// Concatenates strings together, separating them by a delimiter character.
/// @param strings The strings to join.
/// @param delim The character to insert between strings.
/// @return The joined string.
std::string join(std::span<const std::string> strings, const char delim);

/// @brief Removes all occurrences of a character from a string.
/// @param str The string to process.
/// @param unwanted The character to remove.
/// @return The string with all occurrences of unwanted removed.
std::string remove(std::string str, char unwanted);

/// @brief Parses a string to a value of type T
/// @tparam T The type of the value to parse to
/// @param str The string to parse
/// @param t The value to parse to
/// @return true if successful and entire string was consumed, false otherwise
template <class T>
bool parse(std::string_view str, T& t) {
  auto result = std::from_chars(str.data(), str.data() + str.size(), t);
  // Check that there was no error and the complete input string was consumed
  return (result.ec == std::errc{})
         && (result.ptr == (str.data() + str.size()));
}

} // namespace util
