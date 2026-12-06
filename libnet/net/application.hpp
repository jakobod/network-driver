/**
 *  @author    Jakob Otto
 *  @file      application.hpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#pragma once

#include "net/manager_result.hpp"

#include "util/byte_span.hpp"
#include "util/config.hpp"

#include <concepts>
#include <cstdint>
#include <system_error>

namespace net {

/// @brief Models an application that can be stacked on a stream transport.
///
/// To close its connection because of a problem, a callback returns
/// `parent.fail(code)`, which reports `code` as the close reason. Returning
/// manager_result::error without fail() reports net::error::application_failed.
/// @tparam App The application type.
/// @tparam Parent The layer below the application, i.e., the type that is
/// passed as `parent` to the member functions.
template <class App, class Parent>
concept application = requires(App& app,
                               const App& const_app,
                               Parent& parent,
                               const util::config& cfg,
                               util::const_byte_span data,
                               std::uint64_t timeout_id) {
  /// Initializes the application with parent context and configuration.
  { app.init(parent, cfg) } -> std::same_as<std::error_code>;
  /// Prepares data to be written to the network.
  { app.produce(parent) } -> std::same_as<manager_result>;
  /// Indicates if more data is available to produce.
  { const_app.has_more_data() } noexcept -> std::same_as<bool>;
  /// Processes data received from the network.
  { app.consume(parent, data) } -> std::same_as<manager_result>;
  /// Handles timeout events with the given timeout ID.
  { app.handle_timeout(parent, timeout_id) } -> std::same_as<manager_result>;
};

/// @brief Models an application that wants to know why its connection closed,
/// via the optional member `void handle_close(Parent& parent, std::error_code
/// reason)`.
///
/// - It is called exactly once, and only if the application's init()
///   succeeded. After it, the application gets no further calls. It is not
///   called if the connection is still open when the multiplexer is
///   destroyed.
/// - `reason` is never {}. Compare it with net::severity: an abnormal end is
///   `reason != net::severity::info`, a hard failure is
///   `reason == net::severity::failure`. Warnings, e.g., ENOBUFS, are abnormal
///   but no hard failure.
/// - The connection is already closed: data enqueued from here is dropped and
///   timeouts set from here never fire. Adding managers to the multiplexer and
///   shutting it down are allowed.
/// - It can run while one of the application's own callbacks is on the stack,
///   e.g., when the callback shuts the multiplexer down, or when enqueueing
///   fails to register the connection for writing.
/// - It must not throw: an exception terminates the program.
///
/// The member is detected by its signature, so a typo silently disables it.
/// Use `static_assert(net::closable_application<App, Parent>)` to catch that.
/// @tparam App The application type.
/// @tparam Parent The layer below the application.
template <class App, class Parent>
concept closable_application
  = requires(App& app, Parent& parent, std::error_code reason) {
      app.handle_close(parent, reason);
    };

} // namespace net
