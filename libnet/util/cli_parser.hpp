/**
 *  @author    Jakob Otto
 *  @file      cli_parser.hpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#pragma once

#include "util/error.hpp"
#include "util/format.hpp"

#include <concepts>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <ostream>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <vector>

namespace util {

/// @brief Command-line argument parser for structured option handling.
/// Provides registration of options with optional values and parsing of
/// command-line arguments in both long form (--option) and short form (-o)
/// styles. Supports querying parsed options and converting argument values to
/// specific types.
class cli_parser {
public:
  // -- Public member types ----------------------------------------------------

  /// @brief Representation of a command-line option.
  struct option {
    /// @brief Constructs an option with all parameters.
    /// @param id Unique identifier for the option.
    /// @param longform The long form of the option (e.g., "verbose").
    /// @param shortform The short form of the option (e.g., 'v').
    /// @param has_value Whether this option expects a value argument.
    /// @pre The option has a long form or a short form.
    option(std::string id,
           std::string longform,
           char shortform,
           bool has_value);

    /// @brief Unique identifier for this option.
    const std::string id_;
    /// @brief Long form of the option (without dashes).
    const std::string longform_;
    /// @brief Short form of the option (single character).
    const char shortform_;
    /// @brief Whether an argument value is expected.
    const bool has_value_;

    /// @brief Equality comparison with another option.
    /// @param other The option to compare with.
    /// @return True if both options are identical.
    bool operator==(const option& other) const noexcept;

    /// @brief Equality comparison with a longform string.
    /// @param longform The long form to compare with.
    /// @return True if this option has the specified long form.
    bool operator==(const std::string_view& longform) const noexcept;

    /// @brief Equality comparison with a shortform character.
    /// @param shortform The character to compare with.
    /// @return True if this option has the specified short form.
    bool operator==(char shortform) const noexcept;
  };

  /// @brief Type alias for span of command-line arguments.
  using arg_span = std::span<const char*>;

private:
  // -- Private member types ---------------------------------------------------

  /// @brief A set of options with equality-based comparison.
  using option_list = std::vector<option>;
  /// @brief A vector of strings for argument values.
  using string_list = std::vector<std::string>;
  /// @brief Map from option ID to argument values.
  using result_map = std::map<std::string, string_list>;

public:
  // -- Public member constants ------------------------------------------------

  /// @brief Constant indicating no long form option is available.
  static constexpr const char* no_longform = "";
  /// @brief Constant indicating no short form option is available.
  static constexpr const char no_shortform = '\0';

  // -- Adding and parsing options ---------------------------------------------

  /// @brief Registers an option in the parser.
  /// @param opt The option to register.
  /// @pre No registered option has the same id, long form or short form.
  /// @return Reference to this parser for method chaining.
  cli_parser& register_option(option opt);

  /// @brief Constructs and registers an option in the parser.
  /// @tparam Ts Types of arguments for the option constructor.
  /// @param xs Arguments to forward to the option constructor.
  /// @return Reference to this parser for method chaining.
  template <class... Ts>
  cli_parser& register_option(Ts&&... xs) {
    return register_option(option{std::forward<Ts>(xs)...});
  }

  /// @brief Parses command-line arguments using registered options.
  /// @param args The arguments to parse, starting with the program name.
  /// Arguments that don't start with '-' are ignored.
  /// @return std::errc::invalid_argument if args is empty,
  /// util::error::unknown_option for an option that is not registered, or
  /// util::error::missing_option_value for an option without its value.
  /// Options parsed before the failure stay parsed.
  [[nodiscard]] std::error_code parse(arg_span args);

  /// @brief Parses command-line arguments using argc/argv format.
  /// @param argc The number of arguments.
  /// @param argv The argument values (including program name at argv[0]).
  /// @return See parse(arg_span).
  [[nodiscard]] std::error_code parse(int argc, const char** argv);

  // -- Queries ----------------------------------------------------------------

  /// @brief Returns the name of the parsed program.
  /// Extracted from argv[0] during parsing.
  /// @return The program name as a string.
  const std::string& program_name() const noexcept;

  /// @brief Checks if an option with the specified ID exists in parsed
  /// arguments.
  /// @param id The unique ID of the option.
  /// @return True if the option was specified on the command line.
  bool contains_option(const std::string& id) const;

  /// @brief Returns the number of argument values for an option.
  /// @param id The unique ID of the option.
  /// @return The count of values provided for this option, 0 if the option
  /// was not specified.
  std::size_t num_option_values(const std::string& id) const;

  /// @brief Checks whether an option has at least one argument value.
  /// @param id The unique ID of the option.
  /// @return True if the option has at least one value, false if it has none
  /// or was not specified.
  bool has_option_value(const std::string& id) const;

  /// @brief Returns all argument values for an option.
  /// @param id The unique ID of the option.
  /// @return A const reference to the list of argument strings, which is empty
  /// if the option has no values or was not specified.
  const string_list& option_values(const std::string& id) const;

  // -- Option value access/conversion -----------------------------------------

  /// @brief Converts an option value to a string or a number.
  /// @tparam T std::string or an arithmetic type other than bool.
  /// @param id The unique ID of the option.
  /// @param pos The index of the argument (default: 0 for first value).
  /// @return The value, util::error::missing_option_value if the option has no
  /// value at pos, or util::error::invalid_option_value if the value is not a
  /// number of type T (the whole value must be consumed).
  template <class T>
    requires(std::same_as<T, std::string>
             || (std::is_arithmetic_v<T> && !std::same_as<T, bool>) )
  [[nodiscard]] std::expected<T, std::error_code>
  option_value(const std::string& id, std::size_t pos = 0) const {
    const auto* text = find_value(id, pos);
    if (text == nullptr) {
      return std::unexpected{error::missing_option_value};
    }
    if constexpr (std::same_as<T, std::string>) {
      return *text;
    } else {
      T value{};
      if (!util::parse(*text, value)) {
        return std::unexpected{error::invalid_option_value};
      }
      return value;
    }
  }

  /// @brief Converts an option value using a custom conversion function.
  /// @tparam ConversionFunc The type of the conversion function.
  /// @param id The unique ID of the option.
  /// @param conv The conversion function to apply to the string value.
  /// @param pos The index of the argument (default: 0 for first value).
  /// @return The result of applying conv to the value, or
  /// util::error::missing_option_value if the option has no value at pos.
  template <class ConversionFunc>
  [[nodiscard]] auto option_value(const std::string& id,
                                  ConversionFunc conv,
                                  std::size_t pos = 0) const
    -> std::expected<std::invoke_result_t<ConversionFunc, const std::string&>,
                     std::error_code> {
    const auto* text = find_value(id, pos);
    if (text == nullptr) {
      return std::unexpected{error::missing_option_value};
    }
    return conv(*text);
  }

private:
  /// @brief Parses a long-form option (--option or --option=value).
  /// @param opt The long-form option string to parse.
  /// @return The error of the option, if any.
  std::error_code parse_longform_opt(std::string_view opt);

  /// @brief Parses one or more short-form options (-o or -abc).
  /// Handles combined short options and their values.
  /// @param opt The short-form option string(s) to parse.
  /// @param args The remaining arguments (may be consumed for option values).
  /// @return The error of the options, if any.
  std::error_code parse_shortform_opt(std::string_view opt, arg_span& args);

  /// @brief Looks up a parsed option value.
  /// @param id The unique ID of the option.
  /// @param pos The index of the argument.
  /// @return The value, or nullptr if the option or the value doesn't exist.
  const std::string* find_value(const std::string& id, std::size_t pos) const;

  /// @brief The set of registered options.
  option_list options_;
  /// @brief The program name extracted from argv[0].
  std::string program_name_;
  /// @brief Map of parsed option IDs to their argument values.
  result_map parsed_;
};

} // namespace util
