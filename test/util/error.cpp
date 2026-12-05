/**
 *  @author    Jakob Otto
 *  @file      error.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "util/error.hpp"

#include "net_test.hpp"

#include <system_error>

using namespace util;

TEST(util_error_test, converts_to_error_code) {
  const std::error_code err = error::missing_key;
  EXPECT_TRUE(err);
  EXPECT_EQ(err.value(), static_cast<int>(error::missing_key));
  EXPECT_EQ(&err.category(), &error_category());
  EXPECT_EQ(err, error::missing_key);
  EXPECT_NE(err, error::wrong_type);
  EXPECT_EQ(make_error_code(error::missing_key), err);
}

TEST(util_error_test, category) {
  EXPECT_STREQ(error_category().name(), "util");
  const std::error_code system_err{static_cast<int>(error::missing_key),
                                   std::system_category()};
  EXPECT_NE(system_err, error::missing_key);
}

TEST(util_error_test, messages) {
  EXPECT_EQ(std::error_code{error::config_syntax_error}.message(),
            "The configuration has a syntax error");
  EXPECT_EQ(std::error_code{error::unclosed_scope}.message(),
            "A scope of the configuration is never closed");
  EXPECT_EQ(std::error_code{error::unexpected_scope_end}.message(),
            "The configuration closes a scope that was never opened");
  EXPECT_EQ(std::error_code{error::duplicate_key}.message(),
            "The configuration contains a key more than once");
  EXPECT_EQ(std::error_code{error::missing_key}.message(),
            "The configuration has no entry for the key");
  EXPECT_EQ(std::error_code{error::wrong_type}.message(),
            "The configuration entry has another type than requested");
  EXPECT_EQ(std::error_code{error::unknown_option}.message(),
            "Unknown command line option");
  EXPECT_EQ(std::error_code{error::missing_option_value}.message(),
            "The command line option needs a value");
  EXPECT_EQ(std::error_code{error::invalid_option_value}.message(),
            "The value of the command line option is invalid");
  EXPECT_EQ(error_category().message(0), "Unknown error");
}
