/**
 *  @author    Jakob Otto
 *  @file      cli_parser.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "util/cli_parser.hpp"

#include "util/assert.hpp"
#include "util/error.hpp"

#include <algorithm>
#include <compare>
#include <span>

using namespace std::string_literals;

using option = util::cli_parser::option;

namespace util {

option::option(std::string id,
               std::string longform,
               char shortform,
               bool has_value)
  : id_{std::move(id)},
    longform_{std::move(longform)},
    shortform_{shortform},
    has_value_{has_value} {
  ASSERT((longform_ != no_longform) || (shortform_ != no_shortform),
         "An option needs a long or a short form");
}

bool option::operator==(const option& other) const noexcept {
  return (id_ == other.id_)
         || ((longform_ != cli_parser::no_longform)
             && (longform_ == other.longform_))
         || ((shortform_ != cli_parser::no_shortform)
             && (shortform_ == other.shortform_));
}

bool option::operator==(const std::string_view& longform) const noexcept {
  return longform_ == longform;
}

bool option::operator==(char shortform) const noexcept {
  return shortform_ == shortform;
}

cli_parser& cli_parser::register_option(option opt) {
  ASSERT(std::find(options_.begin(), options_.end(), opt) == options_.end(),
         "Option already contained");
  options_.push_back(std::move(opt));
  return *this;
}

std::error_code cli_parser::parse(arg_span args) {
  if (args.empty()) {
    return std::make_error_code(std::errc::invalid_argument);
  }
  program_name_ = std::string{args.front()};
  // Skip the program name
  for (args = args.subspan(1); !args.empty(); args = args.subspan(1)) {
    const std::string_view opt{args.front()};
    // Check wether this is a short/longform option and strip the dashes
    std::error_code err;
    if (opt.starts_with("--")) {
      err = parse_longform_opt(opt.substr(2));
    } else if (opt.starts_with("-")) {
      err = parse_shortform_opt(opt.substr(1), args);
    }
    if (err) {
      return err;
    }
  }
  return {};
}

std::error_code cli_parser::parse(int argc, const char** argv) {
  return parse(arg_span(argv, static_cast<std::size_t>(std::max(argc, 0))));
}

const std::string& cli_parser::program_name() const noexcept {
  return program_name_;
}

bool cli_parser::contains_option(const std::string& id) const {
  return parsed_.contains(id);
}

std::size_t cli_parser::num_option_values(const std::string& id) const {
  return option_values(id).size();
}

bool cli_parser::has_option_value(const std::string& id) const {
  return !option_values(id).empty();
}

const cli_parser::string_list&
cli_parser::option_values(const std::string& id) const {
  static const string_list no_values;
  const auto it = parsed_.find(id);
  return it == parsed_.end() ? no_values : it->second;
}

const std::string* cli_parser::find_value(const std::string& id,
                                          std::size_t pos) const {
  const auto it = parsed_.find(id);
  if ((it == parsed_.end()) || (pos >= it->second.size())) {
    return nullptr;
  }
  return &it->second[pos];
}

std::error_code cli_parser::parse_longform_opt(std::string_view longform) {
  const auto separator = longform.find('=');
  const auto name = longform.substr(0, separator);
  const auto pos
    = std::find_if(options_.begin(), options_.end(), [name](const option& opt) {
        return (opt.longform_ != no_longform) && (opt.longform_ == name);
      });
  if (pos == options_.end()) {
    return error::unknown_option;
  }
  if (pos->has_value_ && (separator == std::string_view::npos)) {
    return error::missing_option_value;
  }
  auto& values = parsed_[pos->id_];
  if (pos->has_value_) {
    values.emplace_back(longform.substr(separator + 1));
  }
  return {};
}

// TODO: allow chaining shortform options (-a -b -c -d -e -> -abcde)
std::error_code cli_parser::parse_shortform_opt(std::string_view opt,
                                                arg_span& args) {
  for (; !opt.empty(); opt.remove_prefix(1)) {
    const auto pos = std::find(options_.begin(), options_.end(), opt.front());
    if (pos == options_.end()) {
      return error::unknown_option;
    }
    if (!pos->has_value_) {
      parsed_.try_emplace(pos->id_);
      continue;
    }
    if (opt.size() > 1) {
      // The following chars are the argument value
      parsed_[pos->id_].emplace_back(opt.substr(1));
      return {};
    }
    // The argument may have been specified with whitespace (-o option)
    if ((args.size() < 2) || std::string_view{args[1]}.starts_with("-")) {
      return error::missing_option_value;
    }
    args = args.subspan(1);
    parsed_[pos->id_].emplace_back(args.front());
    return {};
  }
  return {};
}

} // namespace util
