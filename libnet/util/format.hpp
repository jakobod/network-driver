/**
 *  @author    Jakob Otto
 *  @file      format.hpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#pragma once

#include "net/fwd.hpp"

#include <charconv>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace util {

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
