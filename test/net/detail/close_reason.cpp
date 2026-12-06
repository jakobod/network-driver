/**
 *  @author    Jakob Otto
 *  @file      close_reason.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/detail/close_reason.hpp"

#include "net/error.hpp"

#include "net_test.hpp"

#include <system_error>

using namespace net;

namespace {

const std::error_code info = error::peer_closed;
const std::error_code other_info = error::closed_by_application;
const std::error_code warning
  = std::make_error_code(std::errc::no_buffer_space);
const std::error_code failure
  = std::make_error_code(std::errc::connection_reset);
const std::error_code other_failure = error::submission_failed;

std::error_code merged(std::error_code recorded, std::error_code reason) {
  detail::merge_close_reason(recorded, reason);
  return recorded;
}

std::error_code with_error_default(std::error_code recorded) {
  detail::merge_error_default(recorded);
  return recorded;
}

} // namespace

TEST(close_reason_test, first_reason_is_recorded) {
  EXPECT_EQ(merged({}, info), info);
  EXPECT_EQ(merged({}, warning), warning);
  EXPECT_EQ(merged({}, failure), failure);
}

TEST(close_reason_test, higher_severity_wins) {
  EXPECT_EQ(merged(info, failure), failure);
  EXPECT_EQ(merged(info, warning), warning);
  EXPECT_EQ(merged(warning, failure), failure);
  EXPECT_EQ(merged(failure, info), failure);
  EXPECT_EQ(merged(warning, info), warning);
  EXPECT_EQ(merged(failure, warning), failure);
}

TEST(close_reason_test, first_wins_for_equal_severity) {
  EXPECT_EQ(merged(info, other_info), info);
  EXPECT_EQ(merged(failure, other_failure), failure);
}

TEST(close_reason_test, error_default) {
  EXPECT_EQ(with_error_default({}), error::application_failed);
  EXPECT_EQ(with_error_default(info), error::application_failed);
  EXPECT_EQ(with_error_default(warning), warning);
  EXPECT_EQ(with_error_default(failure), failure);
}
