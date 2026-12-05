/**
 *  @author    Jakob Otto
 *  @file      uri.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/uri.hpp"

#include <memory>
#include <ranges>
#include <stdexcept>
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

TEST(uri_test, invalid_authority_throws_with_reason) {
  const std::pair<const char*, const char*> cases[] = {
    {"tcp://1.2.3:80", "Parsing to v4_address failed: needs exactly 4 octets"},
    {"tcp://1.2.x.4:80",
     "Parsing to v4_address failed: failed to parse octet 'x'"},
    {"tcp://1..3.4:80",
     "Parsing to v4_address failed: failed to parse octet ''"},
    {"tcp://1.2.3.999:80/a?b",
     "Parsing to v4_address failed: failed to parse octet '999'"},
    {"tcp://1.2.3.4",
     "Parsing to v4_endpoint failed: needs address and port, separated by ':'"},
    {"tcp://1.2.3.4:x", "The port is not a number between 0 and 65535"},
  };
  for (const auto& [str, reason] : cases) {
    try {
      net::uri{str};
      ADD_FAILURE() << str << " did not throw";
    } catch (const std::runtime_error& err) {
      EXPECT_STREQ(err.what(), reason) << str;
    }
  }
}
