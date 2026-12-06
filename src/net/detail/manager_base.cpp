/**
 *  @author    Jakob Otto
 *  @file      manager_base.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/detail/manager_base.hpp"

#include "net/detail/close_reason.hpp"
#include "net/detail/multiplexer_base.hpp"

#include "net/manager_result.hpp"

#include "util/assert.hpp"
#include "util/logger.hpp"

namespace net::detail {

manager_base::manager_base(socket handle, multiplexer_base* mpx)
  : handle_{handle}, mpx_{mpx} {
  LOG_TRACE();
}

/// Initializes a manager_base
std::error_code manager_base::init(const util::config&) {
  return {};
}

manager_base::~manager_base() {
  LOG_TRACE();
  shutdown(handle_, operation::read_write);
  close(handle_);
}

bool manager_base::mask_add(operation flag) noexcept {
  if ((mask() & flag) == flag) {
    return false;
  }
  mask_set(mask() | flag);
  return true;
}

bool manager_base::mask_del(operation flag) noexcept {
  if ((mask() & flag) == operation::none) {
    return false;
  }
  mask_set(mask() & ~flag);
  return true;
}

bool manager_base::mask_contains(operation flag) const noexcept {
  return contains(mask(), flag);
}

void manager_base::register_reading() {
  if (!closed() && !mask_contains(operation::read)) {
    mpx()->enable(*this, operation::read);
  }
}

void manager_base::register_writing() {
  if (!closed() && !mask_contains(operation::write)) {
    mpx()->enable(*this, operation::write);
  }
}

uint64_t manager_base::set_timeout_in(std::chrono::steady_clock::duration in) {
  ASSERT(in >= std::chrono::steady_clock::duration{0});
  const auto when = std::chrono::steady_clock::now() + in;
  return set_timeout_at(when);
}

uint64_t
manager_base::set_timeout_at(std::chrono::steady_clock::time_point when) {
  if (closed()) {
    return mpx()->next_timeout_id();
  }
  return mpx()->set_timeout(*this, when);
}

manager_result manager_base::handle_timeout(uint64_t) {
  LOG_ERROR("Default implementation, should never be called");
  ASSERT(false, "Timeout set without overriding the default timeout handler");
  return manager_result::error;
}

manager_result manager_base::fail(std::error_code reason) noexcept {
  record_close_reason(reason);
  return manager_result::error;
}

void manager_base::handle_close(
  [[maybe_unused]] std::error_code reason) noexcept {
  LOG_DEBUG("Closed manager with ",
            NET_ARG2("id", handle().id),
            ": ",
            reason.message());
}

void manager_base::record_close_reason(std::error_code reason) noexcept {
  if (!closed()) {
    merge_close_reason(close_reason_, reason);
  }
}

void manager_base::handle_error(std::error_code err) const {
  mpx()->handle_error(err);
}

} // namespace net::detail
