/**
 *  @author    Jakob Otto
 *  @file      config.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "util/config.hpp"

#include "util/error.hpp"

#include "net_test.hpp"

#include <array>
#include <cerrno>
#include <cstdio>
#include <format>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>

#include <unistd.h>

using namespace std::string_literals;

using util::config;

namespace {

constexpr const char* key1 = "key1";
constexpr const char* key2 = "key2";
constexpr const char* key3 = "key3";
constexpr const char* key4 = "key4";

const std::array<std::pair<std::string, config::entry_type>, 4> sample_entries{
  std::make_pair(key1, "value1"s),
  std::make_pair(key2, true),
  std::make_pair(key3, std::int64_t{123456789}),
  std::make_pair(key4, 1234.5678),
};

struct temp_file {
  // Unique per process, so that parallel runs of a test don't interfere
  temp_file(std::string_view path, std::string_view content)
    : path_{std::format("{}.{}", path, ::getpid())} {
    std::ofstream os{path_};
    os << content;
  }

  ~temp_file() { std::remove(path_.c_str()); }

  const std::string path_;
};

config create_sample_config() {
  util::config cfg;
  EXPECT_FALSE(cfg.add_config_entry(key1, "value1"s));
  EXPECT_FALSE(cfg.add_config_entry(key2, true));
  EXPECT_FALSE(cfg.add_config_entry(key3, std::int64_t{123456789}));
  EXPECT_FALSE(cfg.add_config_entry(key4, 1234.5678));
  return cfg;
}

} // namespace

TEST(config, add_config_entry) {
  const util::config cfg = create_sample_config();
  const auto& dict = cfg.get_entries();
  ASSERT_EQ(dict.size(), sample_entries.size());
  for (const auto& p : sample_entries) {
    EXPECT_EQ(dict.at(p.first), p.second);
  }
}

TEST(config, add_config_entry_rejects_duplicates) {
  util::config cfg = create_sample_config();
  EXPECT_EQ(cfg.add_config_entry(key1, "other"s), util::error::duplicate_key);
  EXPECT_EQ(cfg.add_config_entry(key1, true), util::error::duplicate_key);
  EXPECT_EQ(cfg.get<std::string>(key1), "value1"s);
}

TEST(config, get) {
  const util::config cfg = create_sample_config();

  std::string str;
  bool boolean{false};
  std::int64_t integer{0};
  double floating{0.0};

  str = cfg.get<std::string>(key1).value();
  boolean = cfg.get<bool>(key2).value();
  integer = cfg.get<std::int64_t>(key3).value();
  floating = cfg.get<double>(key4).value();

  //
  EXPECT_EQ(str, "value1"s);
  EXPECT_EQ(boolean, true);
  EXPECT_EQ(integer, std::int64_t{123456789});
  EXPECT_EQ(floating, 1234.5678);

  // Check that the error cases are handled correctly
  EXPECT_EQ(cfg.get<bool>("non_existent_key").error(),
            util::error::missing_key);
  EXPECT_EQ(cfg.get<bool>(key1).error(), util::error::wrong_type);
}

TEST(config, get_or) {
  const util::config cfg = create_sample_config();

  // Check that the contained values are returned correctly
  EXPECT_EQ(cfg.get_or(key1, "other"s), "value1"s);
  EXPECT_EQ(cfg.get_or(key2, false), true);
  EXPECT_EQ(cfg.get_or(key3, std::int64_t{42}), std::int64_t{123456789});
  EXPECT_EQ(cfg.get_or(key4, 42.69), 1234.5678);

  // Check the fallback cases
  EXPECT_EQ(cfg.get_or("non_existent_key", "other"s), "other"s);
  EXPECT_EQ(cfg.get_or("non_existent_key", false), false);
  EXPECT_EQ(cfg.get_or("non_existent_key", std::int64_t{42}), std::int64_t{42});
  EXPECT_EQ(cfg.get_or("non_existent_key", 42.69), 42.69);

  // A wrong type is an error, not a reason to fall back
  const auto wrong = cfg.get_or(key1, 42.69);
  ASSERT_FALSE(wrong);
  EXPECT_EQ(wrong.error(), util::error::wrong_type);
}

TEST(config, has_entry) {
  const util::config cfg = create_sample_config();

  EXPECT_TRUE(cfg.has_entry<std::string>(key1));
  EXPECT_TRUE(cfg.has_entry<bool>(key2));
  EXPECT_TRUE(cfg.has_entry<std::int64_t>(key3));
  EXPECT_TRUE(cfg.has_entry<double>(key4));

  EXPECT_FALSE(cfg.has_entry<bool>("non_existent_key"));
  EXPECT_FALSE(cfg.has_entry<bool>(key1));
}

TEST(config, parse) {
  const temp_file file{"/tmp/config.cfg", R"(
    key1 = value1

    test {
      key2 = true      
      key3 = 123456789
      key4 = 42.69
    }
  )"};

  const auto cfg = config::from_file(file.path_);
  ASSERT_TRUE(cfg);

  EXPECT_EQ(*cfg->get<std::string>("key1"), "value1"s);
  EXPECT_TRUE(*cfg->get<bool>("test.key2"));
  EXPECT_EQ(*cfg->get<std::int64_t>("test.key3"), std::int64_t{123456789});
  EXPECT_EQ(*cfg->get<double>("test.key4"), 42.69);
}

TEST(config, parse_negative_numbers) {
  const temp_file file{"/tmp/config_negative.cfg", "a = -5\nb = -1.5\n"};
  const auto cfg = config::from_file(file.path_);
  ASSERT_TRUE(cfg);
  ASSERT_TRUE(cfg->has_entry<std::int64_t>("a"));
  EXPECT_EQ(*cfg->get<std::int64_t>("a"), -5);
  ASSERT_TRUE(cfg->has_entry<double>("b"));
  EXPECT_EQ(*cfg->get<double>("b"), -1.5);
}

TEST(config, parse_nested_scopes) {
  const temp_file file{"/tmp/config_nested.cfg",
                       "a {\n b {\n c = 1\n }\n d = 2\n}\ne = 3\n"};
  const auto cfg = config::from_file(file.path_);
  ASSERT_TRUE(cfg);
  EXPECT_EQ(*cfg->get<std::int64_t>("a.b.c"), 1);
  EXPECT_EQ(*cfg->get<std::int64_t>("a.d"), 2);
  EXPECT_EQ(*cfg->get<std::int64_t>("e"), 3);
}

TEST(config, parse_errors) {
  const std::pair<const char*, util::error> cases[] = {
    {"}\n", util::error::unexpected_scope_end},
    {"a {\n}\n}\n", util::error::unexpected_scope_end},
    {"a {\nb = 1\n", util::error::unclosed_scope},
    {"a {\nb {\n}\n", util::error::unclosed_scope},
    {"a=\n", util::error::config_syntax_error},
    {"=a\n", util::error::config_syntax_error},
    {"a=b=c\n", util::error::config_syntax_error},
    {"just a line\n", util::error::config_syntax_error},
    {"a=99999999999999999999999\n", util::error::config_syntax_error},
    {"a = 1\na = 2\n", util::error::duplicate_key},
    {"a = 1\nb {\na = 2\n}\n}\n", util::error::unexpected_scope_end},
    {"a {\nb = 1\nb = 2\n}\n", util::error::duplicate_key},
  };
  for (const auto& [content, err] : cases) {
    const temp_file file{"/tmp/config_reason.cfg", content};
    const auto cfg = config::from_file(file.path_);
    ASSERT_FALSE(cfg) << content;
    EXPECT_EQ(cfg.error(), err) << content << ": " << cfg.error().message();
  }
}

TEST(config, same_key_in_different_scopes_is_no_duplicate) {
  const temp_file file{"/tmp/config_scopes.cfg", "a = 1\nb {\na = 2\n}\n"};
  const auto cfg = config::from_file(file.path_);
  ASSERT_TRUE(cfg);
  EXPECT_EQ(*cfg->get<std::int64_t>("a"), 1);
  EXPECT_EQ(*cfg->get<std::int64_t>("b.a"), 2);
}

TEST(config, missing_file_returns_errno) {
  const auto cfg = config::from_file("/nonexistent/dir/config.cfg");
  ASSERT_FALSE(cfg);
  EXPECT_EQ(cfg.error(), std::error_code(ENOENT, std::system_category()));
}
