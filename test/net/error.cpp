/**
 *  @author    Jakob Otto
 *  @file      error.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/error.hpp"

#include "net_test.hpp"

#include <string>
#include <system_error>

using namespace net;

TEST(error_test, converts_to_error_code) {
  const std::error_code err = error::invalid_port;
  EXPECT_TRUE(err);
  EXPECT_EQ(err.value(), static_cast<int>(error::invalid_port));
  EXPECT_EQ(&err.category(), &error_category());
  EXPECT_EQ(err, error::invalid_port);
  EXPECT_NE(err, error::invalid_endpoint);
  EXPECT_EQ(make_error_code(error::invalid_port), err);
}

TEST(error_test, category) {
  EXPECT_STREQ(error_category().name(), "net");
  EXPECT_EQ(&error_category(), &error_category());
  // Values of other categories never compare equal to net::error values
  const std::error_code system_err{static_cast<int>(error::invalid_port),
                                   std::system_category()};
  EXPECT_NE(system_err, error::invalid_port);
}

TEST(error_test, messages) {
  EXPECT_EQ(std::error_code{error::already_initialized}.message(),
            "The multiplexer is already initialized");
  EXPECT_EQ(std::error_code{error::invalid_octet_count}.message(),
            "Parsing to v4_address failed: needs exactly 4 octets");
  EXPECT_EQ(std::error_code{error::invalid_octet}.message(),
            "Parsing to v4_address failed: failed to parse octet");
  EXPECT_EQ(std::error_code{error::invalid_endpoint}.message(),
            "Parsing to v4_endpoint failed: needs address and port, separated "
            "by ':'");
  EXPECT_EQ(std::error_code{error::invalid_port}.message(),
            "The port is not a number between 0 and 65535");
  EXPECT_EQ(std::error_code{error::openssl_error}.message(),
            "OpenSSL operation failed");
  EXPECT_EQ(std::error_code{error::peer_closed}.message(),
            "The peer closed the connection");
  EXPECT_EQ(std::error_code{error::closed_by_application}.message(),
            "The application closed the connection");
  EXPECT_EQ(std::error_code{error::application_failed}.message(),
            "The application failed without giving a reason");
  EXPECT_EQ(std::error_code{error::submission_failed}.message(),
            "Could not submit an operation to io_uring");
  EXPECT_EQ(std::error_code{error::internal_pipe_error}.message(),
            "The command pipe of the multiplexer failed");
  EXPECT_EQ(error_category().message(0), "Unknown error");
}
