/**
 *  @author    Jakob Otto
 *  @file      cli_parser.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "util/cli_parser.hpp"

#include "net_test.hpp"

using namespace util;
using namespace std::string_view_literals;

namespace {

constexpr const std::string_view id_opt1 = "opt1";
constexpr const std::string_view id_opt2 = "opt2";
constexpr const std::string_view id_opt3 = "opt3";

template <class T>
concept has_option_value = requires(const cli_parser& parser) {
  parser.template option_value<T>(std::string{});
};

} // namespace

TEST(cli_parser, register_option) {
  {
    cli_parser parser;
    ASSERT_NO_THROW(parser.register_option(id_opt1.data(), "opt1", 'o', false));
    ASSERT_NO_THROW(parser.register_option(id_opt2.data(), "opt2", 'p', false));
    ASSERT_NO_THROW(parser.register_option(id_opt3.data(), "opt3", 'q', false));
  }
  {
    cli_parser parser;
    ASSERT_NO_THROW(parser.register_option(id_opt1.data(), "opt1", 'o', false)
                      .register_option(id_opt2.data(), "opt2", 'p', false)
                      .register_option(id_opt3.data(), "opt3", 'q', false));
  }
}

// Programming errors are assertions, which only exist if they are enabled
#ifdef LIB_NET_ENABLE_ASSERTIONS

TEST(cli_parser_death_test, invalid_registrations_assert) {
  const auto register_twice = [](const char* id1,
                                 const char* longform1,
                                 char shortform1,
                                 const char* id2,
                                 const char* longform2,
                                 char shortform2) {
    cli_parser parser;
    parser.register_option(id1, longform1, shortform1, false);
    parser.register_option(id2, longform2, shortform2, false);
  };
  EXPECT_DEATH(register_twice("a", "opt1", 'o', "a", "opt2", 'p'), "");
  EXPECT_DEATH(register_twice("a", "opt1", 'o', "b", "opt1", 'p'), "");
  EXPECT_DEATH(register_twice("a", "opt1", 'o', "b", "opt2", 'o'), "");
  EXPECT_DEATH(cli_parser{}.register_option(id_opt1.data(),
                                            cli_parser::no_longform,
                                            cli_parser::no_shortform,
                                            false),
               "");
}

#endif

TEST(cli_parser, parse_longform_options) {
  {
    cli_parser parser;
    ASSERT_NO_THROW(parser.register_option(
      id_opt1.data(), "option", cli_parser::no_shortform, false));
    std::vector<const char*> args{"./program", "--option"};
    ASSERT_FALSE(parser.parse(args));
    EXPECT_EQ(parser.program_name(), "./program"sv);
    EXPECT_TRUE(parser.contains_option(id_opt1.data()));
    EXPECT_EQ(parser.num_option_values(id_opt1.data()), std::size_t{0});
  }
  {
    cli_parser parser;
    ASSERT_NO_THROW(parser.register_option(
      id_opt1.data(), "option", cli_parser::no_shortform, true));
    std::vector<const char*> args{"./program", "--option=argument"};
    ASSERT_FALSE(parser.parse(args));
    EXPECT_EQ(parser.program_name(), "./program"sv);
    EXPECT_TRUE(parser.contains_option(id_opt1.data()));
    EXPECT_EQ(parser.num_option_values(id_opt1.data()), std::size_t{1});
    EXPECT_EQ(parser.option_value<std::string>(id_opt1.data()), "argument");
  }

  {
    cli_parser parser;
    ASSERT_NO_THROW(parser.register_option(
      id_opt1.data(), "option", cli_parser::no_shortform, true));
    std::vector<const char*> args{"./program",
                                  "--option=argument1",
                                  "--option=argument2"};
    ASSERT_FALSE(parser.parse(args));
    EXPECT_EQ(parser.program_name(), "./program"sv);
    EXPECT_TRUE(parser.contains_option(id_opt1.data()));
    EXPECT_EQ(parser.num_option_values(id_opt1.data()), std::size_t{2});
    EXPECT_EQ(parser.option_value<std::string>(id_opt1.data(), 0), "argument1");
    EXPECT_EQ(parser.option_value<std::string>(id_opt1.data(), 1), "argument2");
  }
  {
    cli_parser parser;
    ASSERT_NO_THROW(parser.register_option(
      id_opt1.data(), "option", cli_parser::no_shortform, true));
    std::vector<const char*> args{"./program", "--option"};
    EXPECT_EQ(parser.parse(args), error::missing_option_value);
  }
}

TEST(cli_parser, parse_shortform_options) {
  {
    cli_parser parser;
    ASSERT_NO_THROW(parser.register_option(
      id_opt1.data(), cli_parser::no_longform, 'o', false));
    std::vector<const char*> args{"./program", "-o"};
    ASSERT_FALSE(parser.parse(args));
    EXPECT_EQ(parser.program_name(), "./program"sv);
    EXPECT_TRUE(parser.contains_option(id_opt1.data()));
    EXPECT_EQ(parser.num_option_values(id_opt1.data()), std::size_t{0});
  }
  {
    cli_parser parser;
    ASSERT_NO_THROW(parser.register_option(
      id_opt1.data(), cli_parser::no_longform, 'o', true));
    std::vector<const char*> args{"./program", "-oargument"};
    ASSERT_FALSE(parser.parse(args));
    EXPECT_EQ(parser.program_name(), "./program"sv);
    EXPECT_TRUE(parser.contains_option(id_opt1.data()));
    EXPECT_EQ(parser.num_option_values(id_opt1.data()), std::size_t{1});
    EXPECT_EQ(parser.option_value<std::string>(id_opt1.data()), "argument");
  }
  {
    cli_parser parser;
    ASSERT_NO_THROW(parser.register_option(
      id_opt1.data(), cli_parser::no_longform, 'o', true));
    std::vector<const char*> args{"./program", "-o", "argument"};
    ASSERT_FALSE(parser.parse(args));
    EXPECT_EQ(parser.program_name(), "./program"sv);
    EXPECT_TRUE(parser.contains_option(id_opt1.data()));
    EXPECT_EQ(parser.num_option_values(id_opt1.data()), std::size_t{1});
    EXPECT_EQ(parser.option_value<std::string>(id_opt1.data()), "argument");
  }
  {
    cli_parser parser;
    ASSERT_NO_THROW(
      parser
        .register_option(id_opt1.data(), cli_parser::no_longform, 'a', false)
        .register_option(id_opt2.data(), cli_parser::no_longform, 'b', false)
        .register_option(id_opt3.data(), cli_parser::no_longform, 'c', false));
    std::vector<const char*> args{"./program", "-abc"};
    ASSERT_FALSE(parser.parse(args));
    EXPECT_EQ(parser.program_name(), "./program"sv);
    EXPECT_TRUE(parser.contains_option(id_opt1.data()));
    EXPECT_TRUE(parser.contains_option(id_opt2.data()));
    EXPECT_TRUE(parser.contains_option(id_opt3.data()));
  }
}

TEST(cli_parser, option_value_conversion) {
  // Converting argument to integral type
  {
    cli_parser parser;
    ASSERT_NO_THROW(
      parser.register_option(id_opt1.data(), "option", 'o', true));
    std::vector<const char*> args{"./program", "--option=42"};
    ASSERT_FALSE(parser.parse(args));
    EXPECT_EQ(parser.program_name(), "./program"sv);
    EXPECT_TRUE(parser.contains_option(id_opt1.data()));
    EXPECT_EQ(parser.num_option_values(id_opt1.data()), std::size_t{1});
    EXPECT_EQ(parser.option_value<std::string>(id_opt1.data()), "42");
    EXPECT_EQ(parser.option_value<int>(id_opt1.data()), int{42});
    EXPECT_EQ(parser.option_value<std::size_t>(id_opt1.data()),
              std::size_t{42});
  }
  // Converting argument to floating type
  {
    cli_parser parser;
    ASSERT_NO_THROW(
      parser.register_option(id_opt1.data(), "option", 'o', true));
    std::vector<const char*> args{"./program", "--option=42.69"};
    ASSERT_FALSE(parser.parse(args));
    EXPECT_EQ(parser.program_name(), "./program"sv);
    EXPECT_TRUE(parser.contains_option(id_opt1.data()));
    EXPECT_EQ(parser.num_option_values(id_opt1.data()), std::size_t{1});
    EXPECT_EQ(parser.option_value<std::string>(id_opt1.data()), "42.69");
    EXPECT_EQ(parser.option_value<float>(id_opt1.data()), float{42.69});
    EXPECT_EQ(parser.option_value<double>(id_opt1.data()), double{42.69});
  }
  // Converting to a type that does not fit the value
  {
    cli_parser parser;
    ASSERT_NO_THROW(
      parser.register_option(id_opt1.data(), "option", 'o', true));
    std::vector<const char*> args{"./program", "--option=42.69"};
    ASSERT_FALSE(parser.parse(args));
    EXPECT_EQ(parser.program_name(), "./program"sv);
    EXPECT_TRUE(parser.contains_option(id_opt1.data()));
    EXPECT_EQ(parser.num_option_values(id_opt1.data()), std::size_t{1});
    EXPECT_EQ(parser.option_value<std::string>(id_opt1.data()), "42.69");
    // Not convertible
    EXPECT_EQ(parser.option_value<int>(id_opt1.data()).error(),
              error::invalid_option_value);
    EXPECT_EQ(parser.option_value<std::size_t>(id_opt1.data()).error(),
              error::invalid_option_value);
    // Unsupported types don't compile
    struct dummy {};
    static_assert(!has_option_value<dummy>);
    static_assert(!has_option_value<bool>);
    static_assert(has_option_value<int>);
  }
  // Converting to unsupported type
  {
    cli_parser parser;
    ASSERT_NO_THROW(
      parser.register_option(id_opt1.data(), "option", 'o', true));
    std::vector<const char*> args{"./program", "--option=hello", "-o", "other"};
    ASSERT_FALSE(parser.parse(args));
    EXPECT_EQ(parser.program_name(), "./program"sv);
    EXPECT_TRUE(parser.contains_option(std::string(id_opt1)));
    EXPECT_EQ(parser.num_option_values(id_opt1.data()), std::size_t{2});
    auto conv = [](const std::string& str) {
      return (str == "hello") ? "world" : "what";
    };
    EXPECT_EQ(parser.option_value(id_opt1.data(), conv, 0), "world");
    EXPECT_EQ(parser.option_value(id_opt1.data(), conv, 1), "what");
  }
}

TEST(cli_parser, unknown_options_are_errors) {
  const auto make = [] {
    cli_parser parser;
    parser.register_option("verbose", cli_parser::no_longform, 'v', false)
      .register_option("port", "port", cli_parser::no_shortform, true);
    return parser;
  };
  const std::vector<std::vector<const char*>> cases{
    {"./program", "--unknown"},
    {"./program", "--portal=1"},
    {"./program", "--por=1"},
    {"./program", "-x"},
    {"./program", "-vx"},
    {"./program", "--"},
  };
  for (auto args : cases) {
    auto parser = make();
    EXPECT_EQ(parser.parse(args), error::unknown_option) << args.back();
  }
}

TEST(cli_parser, missing_values_are_errors) {
  const auto make = [] {
    cli_parser parser;
    parser.register_option("out", "out", 'o', true);
    return parser;
  };
  const std::vector<std::vector<const char*>> cases{
    {"./program", "--out"},
    {"./program", "-o"},
    {"./program", "-o", "-x"},
  };
  for (auto args : cases) {
    auto parser = make();
    EXPECT_EQ(parser.parse(args), error::missing_option_value) << args.back();
    EXPECT_FALSE(parser.contains_option("out")) << args.back();
  }
}

TEST(cli_parser, queries_of_options_that_were_not_given) {
  cli_parser parser;
  parser.register_option("out", "out", 'o', true);
  std::vector<const char*> args{"./program"};
  ASSERT_FALSE(parser.parse(args));
  EXPECT_FALSE(parser.contains_option("out"));
  EXPECT_EQ(parser.num_option_values("out"), std::size_t{0});
  EXPECT_FALSE(parser.has_option_value("out"));
  EXPECT_TRUE(parser.option_values("out").empty());
  EXPECT_FALSE(parser.contains_option("unregistered"));
  EXPECT_EQ(parser.num_option_values("unregistered"), std::size_t{0});
}

TEST(cli_parser, empty_arguments) {
  cli_parser parser;
  std::vector<const char*> args;
  EXPECT_EQ(parser.parse(args), std::errc::invalid_argument);
  EXPECT_EQ(parser.parse(0, nullptr), std::errc::invalid_argument);
  EXPECT_EQ(parser.parse(-1, nullptr), std::errc::invalid_argument);
  std::vector<const char*> only_name{"./program"};
  EXPECT_FALSE(parser.parse(only_name));
  EXPECT_EQ(parser.program_name(), "./program");
}

TEST(cli_parser, positional_arguments_are_ignored) {
  cli_parser parser;
  parser.register_option("verbose", cli_parser::no_longform, 'v', false);
  std::vector<const char*> args{"./program", "file", "-v", "-"};
  ASSERT_FALSE(parser.parse(args));
  EXPECT_TRUE(parser.contains_option("verbose"));
}

TEST(cli_parser, missing_option_values_are_errors) {
  cli_parser parser;
  parser.register_option("flag", "flag", cli_parser::no_shortform, false);
  std::vector<const char*> args{"./program", "--flag"};
  ASSERT_FALSE(parser.parse(args));
  EXPECT_EQ(parser.option_value<std::string>("flag").error(),
            error::missing_option_value);
  EXPECT_EQ(parser.option_value<std::string>("other").error(),
            error::missing_option_value);
  EXPECT_EQ(
    parser.option_value("other", [](const std::string&) { return 1; }).error(),
    error::missing_option_value);
}

TEST(cli_parser, parse_argc_argv) {
  cli_parser parser;
  parser.register_option("flag", "flag", cli_parser::no_shortform, false);
  const char* argv[] = {"./program", "--flag"};
  ASSERT_FALSE(parser.parse(2, argv));
  EXPECT_TRUE(parser.contains_option("flag"));
}

TEST(cli_parser, attached_value_is_not_parsed_as_options) {
  cli_parser parser;
  parser.register_option("out", cli_parser::no_longform, 'o', true)
    .register_option("file", cli_parser::no_longform, 'f', false);
  std::vector<const char*> args{"./program", "-ofile"};
  ASSERT_FALSE(parser.parse(args));
  EXPECT_EQ(parser.option_value<std::string>("out"), "file");
  EXPECT_FALSE(parser.contains_option("file"));
}
