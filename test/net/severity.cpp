/**
 *  @author    Jakob Otto
 *  @file      severity.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/severity.hpp"

#include "net/error.hpp"

#include "util/error.hpp"

#include "net_test.hpp"

#include <cerrno>
#include <string>
#include <system_error>

using namespace net;

namespace {

std::error_code system_code(int err) {
  return {err, std::system_category()};
}

} // namespace

TEST(severity_test, category) {
  EXPECT_STREQ(severity_category().name(), "severity");
  EXPECT_EQ(&severity_category(), &severity_category());
  const std::error_condition cond = severity::warning;
  EXPECT_EQ(&cond.category(), &severity_category());
  EXPECT_EQ(cond.value(), static_cast<int>(severity::warning));
  EXPECT_EQ(cond.message(), "warning");
  EXPECT_EQ(std::error_condition{severity::info}.message(), "info");
  EXPECT_EQ(std::error_condition{severity::failure}.message(), "failure");
  EXPECT_EQ(severity_category().message(0), "Unknown severity");
}

TEST(severity_test, empty_code_matches_nothing) {
  const std::error_code none;
  EXPECT_FALSE(none == severity::info);
  EXPECT_FALSE(none == severity::warning);
  EXPECT_FALSE(none == severity::failure);
  EXPECT_FALSE(system_code(0) == severity::failure);
}

TEST(severity_test, info) {
  const std::error_code codes[] = {
    make_error_code(error::peer_closed),
    make_error_code(error::closed_by_application),
    make_error_code(std::errc::operation_canceled),
    system_code(ECANCELED),
  };
  for (const auto& code : codes) {
    EXPECT_EQ(code, severity::info) << code.message();
    EXPECT_NE(code, severity::warning) << code.message();
    EXPECT_NE(code, severity::failure) << code.message();
  }
}

TEST(severity_test, warning) {
  const std::errc errcs[] = {
    std::errc::too_many_files_open,
    std::errc::too_many_files_open_in_system,
    std::errc::no_buffer_space,
    std::errc::not_enough_memory,
  };
  for (const auto errc : errcs) {
    const auto generic = make_error_code(errc);
    EXPECT_EQ(generic, severity::warning) << generic.message();
    EXPECT_NE(generic, severity::info) << generic.message();
    EXPECT_NE(generic, severity::failure) << generic.message();
    const auto system = system_code(static_cast<int>(errc));
    EXPECT_EQ(system, severity::warning) << system.message();
    EXPECT_NE(system, severity::failure) << system.message();
  }
  EXPECT_EQ(system_code(EMFILE), severity::warning);
  EXPECT_EQ(system_code(ENFILE), severity::warning);
  EXPECT_EQ(system_code(ENOBUFS), severity::warning);
  EXPECT_EQ(system_code(ENOMEM), severity::warning);
}

TEST(severity_test, failure) {
  const std::error_code codes[] = {
    make_error_code(error::invalid_port),
    make_error_code(error::submission_failed),
    make_error_code(error::application_failed),
    make_error_code(error::internal_pipe_error),
    make_error_code(error::openssl_error),
    make_error_code(util::error::missing_key),
    make_error_code(std::errc::invalid_argument),
    system_code(ECONNRESET),
    system_code(EPIPE),
  };
  for (const auto& code : codes) {
    EXPECT_EQ(code, severity::failure) << code.message();
    EXPECT_NE(code, severity::info) << code.message();
    EXPECT_NE(code, severity::warning) << code.message();
  }
}
