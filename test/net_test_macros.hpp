/**
 *  @author    Jakob Otto
 *  @file      net_test_macros.hpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#pragma once

#include "net/manager_result.hpp"

#include "net/socket/socket.hpp"
#include "net/socket/tcp_stream_socket.hpp"

#include "util/byte_span.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <expected>
#include <functional>
#include <iostream>
#include <system_error>
#include <utility>

using namespace std::chrono_literals;

namespace net::test::detail {

/// @brief Helper to extract and validate std::expected values in tests.
/// Unpacks an std::expected<T, std::error_code>, asserting the value exists and
/// fails
/// the test if an error occurred. Implicit conversion allows natural usage.
/// @tparam T The value type being unpacked.
template <class T>
struct unpacker {
  /// @brief Constructs unpacker from an std::expected<T, std::error_code>.
  /// Fails the test if it contains an error, otherwise extracts value.
  /// @param result The std::expected<T, std::error_code> to unpack.
  explicit unpacker(const std::expected<T, std::error_code>& result) {
    if (!result) {
      ADD_FAILURE() << "Failed to unpack value: " << result.error().message();
    } else {
      value_ = *result;
    }
  }

  /// @brief Move constructor form for rvalue std::expected references.
  explicit unpacker(std::expected<T, std::error_code>&& result) {
    if (!result) {
      ADD_FAILURE() << "Failed to unpack value: " << result.error().message();
    } else {
      value_ = std::move(*result);
    }
  }

  /// @brief Implicit conversion to the value type.
  /// Allows the unpacker to be used directly as a T.
  /// @return The unpacked value.
  T unpack() && { return std::move(value_); }

private:
  T value_;
};

} // namespace net::test::detail

/// @brief Streams a colored info message for test output.
#define MESSAGE() std::cerr << "\033[0;33m" << "[   info   ] " << "\033[m"

/// @brief Expects an error code to be empty, i.e., success.
/// Expects the expression to not have an error; fails with message if it does.
/// @param expr The expression returning a std::error_code to check.
#define EXPECT_NO_ERROR(expr)                                                  \
  do {                                                                         \
    auto err = (expr);                                                         \
    EXPECT_FALSE(static_cast<bool>(err))                                       \
      << #expr << " returned an error: " << err.message() << std::endl;        \
  } while (false)

/// @brief Asserts an error code to be empty; fails entire test if
/// it holds an error. Asserts (stronger than EXPECT) that the expression
/// succeeds.
/// @param expr The expression returning a std::error_code to check.
#define ASSERT_NO_ERROR(expr)                                                  \
  do {                                                                         \
    auto err = (expr);                                                         \
    ASSERT_FALSE(static_cast<bool>(err))                                       \
      << #expr << " returned an error: " << err.message() << std::endl;        \
  } while (false)

/// @brief Expects an error code to hold an error.
/// Expects the expression to have an error; fails with message if it doesn't.
/// @param expr The expression returning a std::error_code to check.
#define EXPECT_ERROR(expr)                                                     \
  do {                                                                         \
    auto err = (expr);                                                         \
    EXPECT_TRUE(static_cast<bool>(err))                                        \
      << #expr << " did NOT return an error" << std::endl;                     \
  } while (false)

/// @brief Asserts an error code to hold an error; fails entire test if
/// it is empty. Asserts (stronger than EXPECT) that the expression fails.
/// @param expr The expression returning a std::error_code to check.
#define ASSERT_ERROR(expr)                                                     \
  do {                                                                         \
    auto err = (expr);                                                         \
    ASSERT_TRUE(static_cast<bool>(err))                                        \
      << #expr << " did NOT return an error" << std::endl;                     \
  } while (false)

/// @brief Unpacks a std::expected variable, extracting the value and failing if
/// error. Usage: `auto value = UNPACK_VARIABLE(expected_result);` The unpacker
/// validates the result and extracts the value implicitly.
#define UNPACK_VARIABLE(var) net::test::detail::unpacker{var}.unpack()

/// @brief Executes an expression and unpacks its std::expected result.
/// Convenience macro combining expression execution with unpacking.
/// Usage: `auto value = UNPACK_EXPRESSION(some_function());`
#define UNPACK_EXPRESSION(expr) net::test::detail::unpacker{expr}.unpack()
