/**
 *  @author    Jakob Otto
 *  @file      severity.hpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#pragma once

#include <system_error>

namespace net {

/// @brief Classifies a std::error_code of any category by how serious it is.
/// A severity is a std::error_condition, so a code is compared with it:
/// `if (reason == net::severity::failure)`. This is the one place that
/// classifies codes; it knows the codes of net, util, system and generic.
///
/// Return values of functions carry only failures, so a non-zero code returned
/// by a call means the call failed. Severity is for codes that are reported
/// without the call failing, e.g., the reason a connection was closed.
///
/// A code matches exactly one severity:
/// - `info`: net::error::peer_closed, net::error::closed_by_application and
///   operation canceled (std::errc::operation_canceled or ECANCELED).
/// - `warning`: resource exhaustion, i.e., EMFILE, ENFILE, ENOBUFS and ENOMEM
///   (as system or generic code).
/// - `failure`: every other non-zero code.
///
/// An empty code ({}) matches no severity.
enum class severity : int {
  /// The connection ended in an expected way.
  info = 1,
  /// An operation failed because of a lack of resources, which may recover.
  warning,
  /// Everything else that went wrong.
  failure,
};

/// @brief Returns the category of the conditions in net::severity.
/// @return The category, which is the same object for every call.
const std::error_category& severity_category() noexcept;

/// @relates severity
/// @brief Converts a net::severity to a std::error_condition.
/// @param sev The severity to convert.
/// @return The condition with net::severity_category().
std::error_condition make_error_condition(severity sev) noexcept;

} // namespace net

/// @brief Enables the implicit conversion from net::severity to
/// std::error_condition.
template <>
struct std::is_error_condition_enum<net::severity> : std::true_type {};
