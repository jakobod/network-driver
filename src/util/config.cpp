/**
 *  @author    Jakob Otto
 *  @file      config.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "util/config.hpp"

#include "util/error.hpp"
#include "util/format.hpp"
#include "util/logger.hpp"

#include <algorithm>
#include <cerrno>
#include <format>
#include <fstream>
#include <optional>
#include <stack>
#include <string_view>
#include <system_error>

using dictionary = util::config::dictionary;

namespace {

/// @brief Checks wether the string encodes a boolean value
/// @param value  The string to check
/// @returns true in case the string encodes a boolean value, false otherwise
bool is_bool(const std::string_view value) {
  return (value == "true") || (value == "false");
}

/// @brief Removes the leading minus of a number
std::string_view remove_sign(std::string_view value) {
  return value.starts_with('-') ? value.substr(1) : value;
}

/// @brief Checks wether the value encodes a double value
/// @param value  The string to check
/// @returns true in case the string encodes a double value, false otherwise
bool is_double(std::string_view value) {
  value = remove_sign(value);
  if (std::count(value.begin(), value.end(), '.') != 1) {
    return false;
  }
  return std::all_of(value.begin(), value.end(), [](const char c) {
    return (((c >= '0') && (c <= '9')) || (c == '.'));
  });
}

/// @brief Checks wether the value encodes an integer value
/// @param value  The string to check
/// @returns true in case the string encodes an integer value, false otherwise
bool is_integer(std::string_view value) {
  value = remove_sign(value);
  if (value.empty() || (std::count(value.begin(), value.end(), '.') != 0)) {
    return false;
  }
  return std::all_of(value.begin(), value.end(), [](const char c) {
    return ((c >= '0') && (c <= '9'));
  });
}

/// Parses the lines of a config file into a dictionary
class file_parser {
public:
  /// Parses the next line of the file
  std::error_code parse(std::string line) {
    ++line_number_;
    // Remove all space characters and skip the line if it is empty
    line = util::remove(line, ' ');
    if (line.empty()) {
      return {};
    }
    // Manage the scope
    if (line.find('{') != std::string::npos) {
      auto new_scope = util::remove(line, '{') + '.';
      prefix_lengths_.push(new_scope.size());
      prefix_.append(new_scope);
      return {};
    }
    if (line.find('}') != std::string::npos) {
      if (prefix_lengths_.empty()) {
        return fail(util::error::unexpected_scope_end, line);
      }
      prefix_.resize(prefix_.size() - prefix_lengths_.top());
      prefix_lengths_.pop();
      return {};
    }
    return parse_entry(line);
  }

  /// Checks that the file ended in the outermost scope and returns the result
  std::expected<dictionary, std::error_code> finish() {
    if (!prefix_lengths_.empty()) {
      return std::unexpected{fail(util::error::unclosed_scope,
                                  std::format("{} scope(s) open at end of file",
                                              prefix_lengths_.size()))};
    }
    return std::move(dict_);
  }

private:
  std::error_code parse_entry(const std::string& line) {
    const auto parts = util::split(line, '=');
    if ((parts.size() != 2) || parts.front().empty() || parts.back().empty()) {
      return fail(util::error::config_syntax_error, line);
    }
    const auto value = parse_value(parts.back());
    if (!value) {
      return fail(util::error::config_syntax_error, line);
    }
    if (!dict_.emplace(prefix_ + std::string{parts.front()}, *value).second) {
      return fail(util::error::duplicate_key, line);
    }
    return {};
  }

  static std::optional<util::config::entry_type>
  parse_value(std::string_view str) {
    if (is_bool(str)) {
      return str == "true";
    }
    if (is_double(str)) {
      return parse_number<double>(str);
    }
    if (is_integer(str)) {
      return parse_number<std::int64_t>(str);
    }
    return std::string{str};
  }

  template <class T>
  static std::optional<util::config::entry_type>
  parse_number(std::string_view str) {
    if (T value{}; util::parse(str, value)) {
      return value;
    }
    return std::nullopt;
  }

  /// Logs the position of the error, which the error code can't carry
  std::error_code fail(util::error err,
                       [[maybe_unused]] std::string_view context) {
    LOG_ERROR("config line ", line_number_, ": ", context);
    return err;
  }

  dictionary dict_;
  std::string prefix_;
  std::stack<std::size_t> prefix_lengths_;
  std::size_t line_number_ = 0;
};

} // namespace

namespace util {

std::expected<config, std::error_code>
config::from_file(const std::string& config_path) {
  std::ifstream is{config_path};
  if (!is) {
    const int err = errno;
    if (err == 0) {
      return std::unexpected{std::make_error_code(std::errc::io_error)};
    }
    return std::unexpected{std::error_code{err, std::system_category()}};
  }
  file_parser parser;
  std::string line;
  while (std::getline(is, line)) {
    if (const auto err = parser.parse(std::move(line))) {
      return std::unexpected{err};
    }
  }
  if (is.bad()) {
    return std::unexpected{std::make_error_code(std::errc::io_error)};
  }
  auto dict = parser.finish();
  if (!dict) {
    return std::unexpected{dict.error()};
  }
  config result;
  result.config_values_ = std::move(*dict);
  return result;
}

const dictionary& config::get_entries() const noexcept {
  return config_values_;
}

} // namespace util
