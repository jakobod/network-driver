/**
 *  @author    Jakob Otto
 *  @file      uri.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/uri.hpp"

#include "util/error_or.hpp"
#include "util/exception.hpp"

#include <memory>
#include <ranges>
#include <string>
#include <vector>

#include "net_test.hpp"

using namespace net;

TEST(uri_test, parse) {
  const std::string uri_str{
    "https://127.0.0.1:21345/path/to/somewhere?query=value#fragment"};
  ASSERT_NO_THROW(net::uri{uri_str});
  net::uri uri{uri_str};
  ASSERT_EQ(uri_str, uri.original());
  ASSERT_EQ("https", uri.scheme());

  const std::vector<std::string> path{"path", "to", "somewhere"};
  ASSERT_TRUE(std::equal(path.begin(), path.end(), uri.path().begin()));

  const std::vector<std::string> queries{"query=value"};
  ASSERT_TRUE(
    std::equal(queries.begin(), queries.end(), uri.queries().begin()));

  const std::vector<std::string> fragments{"fragment"};
  ASSERT_TRUE(
    std::equal(fragments.begin(), fragments.end(), uri.fragments().begin()));
}

TEST(uri_test, copy_does_not_refer_to_source) {
  auto source = std::make_unique<net::uri>("tcp://127.0.0.1:80/path");
  const net::uri copy{*source};
  const auto* begin = copy.original().data();
  const auto* end = begin + copy.original().size();
  EXPECT_GE(copy.scheme().data(), begin);
  EXPECT_LT(copy.scheme().data(), end);
  source.reset();
  EXPECT_EQ(copy.scheme(), "tcp");
}

TEST(uri_test, optional_scheme_and_nested_uri) {
  const net::uri no_scheme{"127.0.0.1:80/a"};
  EXPECT_EQ(no_scheme.scheme(), "");
  EXPECT_EQ(no_scheme.authority().port(), 80);
  EXPECT_NO_THROW(net::uri{"tcp://1.2.3.4:80/?next=http://x"});
}
