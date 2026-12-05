/**
 *  @author    Jakob Otto
 *  @file      format.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "util/format.hpp"

#include "net_test.hpp"

#include <algorithm>
#include <array>

TEST(format_test, split_string_by_string_delimiter) {
  std::array<std::string, 9> expected{"1", "2", "3", "4", "5",
                                      "6", "7", "8", "9"};
  const auto res = util::split("1--2--3--4--5--6--7--8--9", "--");
  ASSERT_EQ(res.size(), expected.size());
  ASSERT_TRUE(std::equal(res.begin(), res.end(), expected.begin()));
}

TEST(format_test, split_string_by_char_delimiter) {
  std::array<std::string, 9> expected{"1", "2", "3", "4", "5",
                                      "6", "7", "8", "9"};
  const auto res = util::split("1-2-3-4-5-6-7-8-9", '-');
  ASSERT_EQ(res.size(), expected.size());
  ASSERT_TRUE(std::equal(res.begin(), res.end(), expected.begin()));
}

TEST(format_test, join_string) {
  const std::string_view expected{"1-2-3-4-5-6-7-8-9"};
  const std::vector<std::string> parts{"1", "2", "3", "4", "5",
                                       "6", "7", "8", "9"};
  const auto res = util::join(parts, '-');
  ASSERT_EQ(expected, res);
}
