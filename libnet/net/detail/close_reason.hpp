/**
 *  @author    Jakob Otto
 *  @file      close_reason.hpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#pragma once

#include <system_error>

namespace net::detail {

/// @brief Merges a newly reported close reason into the recorded one.
/// The reason with the higher net::severity wins (failure > warning > info);
/// for equal severity the recorded one stays. A later failure therefore
/// replaces an earlier info reason such as net::error::peer_closed.
/// @param recorded The reason recorded so far, {} if none. Receives the result.
/// @param reason The new reason. Must not be {}.
void merge_close_reason(std::error_code& recorded,
                        std::error_code reason) noexcept;

/// @brief Applies the default reason of an `error` verdict.
/// Sets net::error::application_failed if nothing or only an info reason is
/// recorded, and keeps warnings and failures, which already say what went
/// wrong.
/// @param recorded The reason recorded so far, {} if none. Receives the result.
void merge_error_default(std::error_code& recorded) noexcept;

} // namespace net::detail
