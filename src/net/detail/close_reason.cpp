/**
 *  @author    Jakob Otto
 *  @file      close_reason.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/detail/close_reason.hpp"

#include "net/error.hpp"
#include "net/severity.hpp"

#include "util/assert.hpp"

namespace {

/// Orders the reasons by severity, {} below every reason.
enum class rank : int { none, info, warning, failure };

rank rank_of(std::error_code reason) noexcept {
  if (reason == net::severity::failure) {
    return rank::failure;
  }
  if (reason == net::severity::warning) {
    return rank::warning;
  }
  if (reason == net::severity::info) {
    return rank::info;
  }
  return rank::none;
}

} // namespace

namespace net::detail {

void merge_close_reason(std::error_code& recorded,
                        std::error_code reason) noexcept {
  ASSERT(static_cast<bool>(reason), "A close reason must not be empty");
  if (rank_of(reason) > rank_of(recorded)) {
    recorded = reason;
  }
}

void merge_error_default(std::error_code& recorded) noexcept {
  if (rank_of(recorded) <= rank::info) {
    recorded = error::application_failed;
  }
}

} // namespace net::detail
