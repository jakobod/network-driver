/**
 *  @author    Jakob Otto
 *  @file      config.hpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#pragma once

#include "meta/concepts.hpp"

#include "util/error.hpp"

#include <cstdint>
#include <expected>
#include <string>
#include <system_error>
#include <unordered_map>
#include <variant>

namespace util {

/// @brief Configuration storage and management for runtime parameters.
/// Stores configuration key-value pairs, supporting bool, int64_t, double,
/// and std::string values. Can be populated from configuration files or
/// programmatically at runtime.
class config {
public:
  // -- Public member types ----------------------------------------------------

  /// @brief Type of the key used for mapping the entries
  using key_type = std::string;
  /// @brief Type of the entries (variant of bool, int64_t, double, std::string)
  using entry_type = std::variant<bool, std::int64_t, double, std::string>;
  /// @brief Type of the dictionary used for mapping the entries
  using dictionary = std::unordered_map<key_type, entry_type>;

  /// @brief Constructs an empty configuration instance.
  config() = default;

  /// @brief Copy constructor.
  /// @param other The configuration to copy.
  config(const config& other) = default;

  /// @brief Move constructor.
  /// @param other The configuration to move from.
  config(config&& other) = default;

  /// @brief Copy assignment operator.
  /// @param other The configuration to copy.
  /// @return Reference to this.
  config& operator=(const config& other) noexcept = default;

  /// @brief Move assignment operator.
  /// @param other The configuration to move from.
  /// @return Reference to this.
  config& operator=(config&& other) noexcept = default;

  /// @brief Creates a configuration from a file.
  /// Lines have the form `key = value`, `name {` opens a scope whose keys get
  /// the prefix `name.`, and `}` closes it. On a syntax error the line is
  /// logged, because the error code can't carry it.
  /// @param config_path Path to the configuration file.
  /// @return The configuration. Otherwise the errno of a file that can't be
  /// opened (std::errc::io_error if errno is 0) or a read error, or
  /// util::error::config_syntax_error, unclosed_scope, unexpected_scope_end or
  /// duplicate_key.
  [[nodiscard]] static std::expected<config, std::error_code>
  from_file(const std::string& config_path);

  /// @brief Adds a single configuration entry.
  /// @tparam Entry The value type (must be bool, int64_t, double, or string).
  /// @param key The configuration key.
  /// @param entry The configuration value.
  /// @return util::error::duplicate_key if the key already has an entry, which
  /// stays unchanged. Success otherwise.
  template <meta::one_of<bool, std::int64_t, double, std::string> Entry>
  [[nodiscard]] std::error_code add_config_entry(key_type key, Entry entry) {
    if (!config_values_.emplace(std::move(key), std::move(entry)).second) {
      return error::duplicate_key;
    }
    return {};
  }

  /// @brief Checks if the configuration contains a specific typed entry.
  /// @tparam T The expected value type.
  /// @param key The configuration key.
  /// @return True if the configuration contains the key with the specified
  /// type.
  template <meta::one_of<bool, std::int64_t, double, std::string> T>
  bool has_entry(const key_type& key) const {
    if (!config_values_.contains(key)) {
      return false;
    }
    return std::holds_alternative<T>(config_values_.at(key));
  }

  /// @brief Retrieves a configuration entry of a specific type.
  /// @tparam T The value type to retrieve.
  /// @param key The configuration key.
  /// @return A copy of the value, or util::error::missing_key if there is no
  /// entry for the key, or util::error::wrong_type if the entry has another
  /// type.
  template <meta::one_of<bool, std::int64_t, double, std::string> T>
  [[nodiscard]] std::expected<T, std::error_code>
  get(const key_type& key) const {
    const auto pos = config_values_.find(key);
    if (pos == config_values_.end()) {
      return std::unexpected{error::missing_key};
    }
    if (const auto* value = std::get_if<T>(&pos->second)) {
      return *value;
    }
    return std::unexpected{error::wrong_type};
  }

  /// @brief Retrieves a configuration entry with a fallback value.
  /// @tparam T The value type to retrieve.
  /// @param key The configuration key.
  /// @param fallback The value to return if there is no entry for the key.
  /// @return A copy of the value, the fallback if there is no entry for the
  /// key, or util::error::wrong_type if the entry has another type.
  template <meta::one_of<bool, std::int64_t, double, std::string> T>
  [[nodiscard]] std::expected<T, std::error_code>
  get_or(const key_type& key, T fallback) const {
    auto result = get<T>(key);
    if (!result && (result.error() == error::missing_key)) {
      return fallback;
    }
    return result;
  }

  /// @brief Retrieves all configuration entries.
  /// @return A const reference to the configuration dictionary.
  const dictionary& get_entries() const noexcept;

private:
  /// @brief The dictionary containing all configuration values.
  dictionary config_values_;
};

} // namespace util
