/**
 *  @author    Jakob Otto
 *  @file      uri.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/uri.hpp"

#include "net/error.hpp"

#include <memory>
#include <ranges>
#include <string>
#include <vector>

#include "net_test.hpp"

using namespace net;

TEST(uri_test, parse) {
  const std::string uri_str{
    "https://127.0.0.1:21345/path/to/somewhere?query=value#fragment"};
  auto maybe_uri = net::uri::make(uri_str);
  ASSERT_TRUE(maybe_uri);
  const auto& uri = *maybe_uri;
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
  auto source
    = std::make_unique<net::uri>(*net::uri::make("tcp://127.0.0.1:80/path"));
  const net::uri copy{*source};
  const auto* begin = copy.original().data();
  const auto* end = begin + copy.original().size();
  EXPECT_GE(copy.scheme().data(), begin);
  EXPECT_LT(copy.scheme().data(), end);
  source.reset();
  EXPECT_EQ(copy.scheme(), "tcp");
}

TEST(uri_test, optional_scheme_and_nested_uri) {
  const auto no_scheme = *net::uri::make("127.0.0.1:80/a");
  EXPECT_EQ(no_scheme.scheme(), "");
  EXPECT_EQ(no_scheme.authority().port(), 80);
  EXPECT_TRUE(net::uri::make("tcp://1.2.3.4:80/?next=http://x"));
}

TEST(uri_test, invalid_authority_returns_error) {
  const std::pair<const char*, error> cases[] = {
    {"tcp://1.2.3:80", error::invalid_octet_count},
    {"tcp://1.2.x.4:80", error::invalid_octet},
    {"tcp://1..3.4:80", error::invalid_octet},
    {"tcp://1.2.3.999:80/a?b", error::invalid_octet},
    {"tcp://1.2.3.4", error::invalid_endpoint},
    {"", error::invalid_endpoint},
    {"tcp://1.2.3.4:x", error::invalid_port},
    {"tcp://1.2.3.4:70000", error::invalid_port},
  };
  for (const auto& [str, err] : cases) {
    const auto res = net::uri::make(str);
    ASSERT_FALSE(res) << str;
    EXPECT_EQ(res.error(), err) << str;
  }
}
