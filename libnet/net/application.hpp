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

} // namespace net
