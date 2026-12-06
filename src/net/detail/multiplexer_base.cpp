/**
 *  @author    Jakob Otto
 *  @file      multiplexer_base.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/detail/multiplexer_base.hpp"

#include "net/detail/close_reason.hpp"
#include "net/detail/event_handler.hpp"
#include "net/detail/pollset_updater.hpp"

#include "net/error.hpp"
#include "net/manager_result.hpp"

#include "net/socket/tcp_accept_socket.hpp"

#include "net/ip/v4_address.hpp"
#include "net/ip/v4_endpoint.hpp"

#include "util/config.hpp"
#include "util/logger.hpp"

#include <vector>

namespace net::detail {

// -- Thread functions -------------------------------------------------------

/// Creates a thread that runs this multiplexer indefinately.
void multiplexer_base::start() {
  LOG_TRACE();
  if (!running_) {
    running_ = true;
    mpx_thread_ = std::thread(&multiplexer_base::run, this);
  }
}

void multiplexer_base::run() {
  LOG_TRACE();
  set_thread_id(std::this_thread::get_id());
  while (running_) {
    auto err = poll_once(true);
    if (err) {
      running_ = false;
    }
  }
}

/// Shuts the multiplexer down!
void multiplexer_base::shutdown() {
  LOG_TRACE();
  if (is_multiplexer_thread()) {
    if (shutting_down_.exchange(true)) {
      return; // Errors during the shutdown may end up here again
    }
    LOG_DEBUG("multiplexer shutting down");
    // Removing a manager runs its handle_close, which may change the map
    std::vector<net::socket> handles;
    handles.reserve(managers_.size());
    for (const auto& entry : managers_) {
      handles.emplace_back(entry.first);
    }
    for (const auto handle : handles) {
      const auto it = managers_.find(handle.id);
      if ((it == managers_.end()) || (handle == pipe_reader_)) {
        continue;
      }
      const manager_base_ptr mgr = it->second;
      mgr->record_close_reason(
        std::make_error_code(std::errc::operation_canceled));
      disable(*mgr, operation::read_accept, false);
      if (mgr->mask() == operation::none) {
        del(handle);
      }
    }
    close(pipe_writer_);
    pipe_writer_ = pipe_socket{};
  } else if (!shutting_down_) {
    LOG_DEBUG("requesting multiplexer shutdown");
    auto res
      = write_to_pipe(pollset_opcode::shutdown, nullptr, operation::none);
    if (res != 10) {
      LOG_ERROR("could not write shutdown code to pipe: ",
                last_socket_error_as_string());
      std::terminate(); // Can't be handled by shutting down, if shutdown fails.
    }
  }
}

/// Joins with the multiplexer.
void multiplexer_base::join() {
  LOG_TRACE();
  if (mpx_thread_.joinable()) {
    LOG_DEBUG("joining on multiplexer thread");
    mpx_thread_.join();
  }
}

bool multiplexer_base::is_running() const noexcept {
  return mpx_thread_.joinable();
}

void multiplexer_base::set_thread_id(std::thread::id tid) noexcept {
  mpx_thread_id_ = tid;
}

// -- Timeout management -------------------------------------------------------

std::uint64_t
multiplexer_base::set_timeout(manager_base& mgr,
                              std::chrono::steady_clock::time_point when) {
  LOG_TRACE();
  LOG_DEBUG("Setting timeout ",
            current_timeout_id_,
            " on ",
            NET_ARG2("mgr", mgr.handle().id));
  const auto id = next_timeout_id();
  timeouts_.emplace(mgr.handle().id, when, id);
  current_timeout_ = current_timeout_ ? std::min(when, *current_timeout_)
                                      : when;
  return id;
}

void multiplexer_base::handle_timeouts() {
  LOG_TRACE();
  // Timeouts that are set while handling are not due before the next poll
  const auto now = std::chrono::steady_clock::now();
  while (!timeouts_.empty() && (timeouts_.begin()->when() <= now)) {
    const auto entry = *timeouts_.begin();
    timeouts_.erase(timeouts_.begin());
    if (const auto it = managers_.find(entry.handle()); it != managers_.end()) {
      // Keeps the manager alive, as it may be removed while handling
      const auto mgr = it->second;
      mgr->handle_timeout(entry.id());
    }
  }

  // Update current timeout to the next expiring timeout, if any
  if (timeouts_.empty()) {
    LOG_DEBUG("No further timeouts registered");
    current_timeout_ = std::nullopt;
  } else {
    LOG_DEBUG("Next timeout with ", NET_ARG2("id", timeouts_.begin()->id()));
    current_timeout_ = timeouts_.begin()->when();
  }
}

// -- Manager registration -----------------------------------------------------

bool multiplexer_base::drop_if_shutting_down(
  [[maybe_unused]] const manager_base& mgr) const {
  if (!shutting_down_) {
    return false;
  }
  LOG_DEBUG("Dropping manager with ",
            NET_ARG2("id", mgr.handle().id),
            " added during shutdown");
  return true;
}

bool multiplexer_base::insert_and_init(const manager_base_ptr& mgr) {
  managers_.emplace(mgr->handle().id, mgr);
  num_managers_ = managers_.size();
  if (auto err = mgr->init(cfg())) {
    // Does nothing if init already closed the manager
    mgr->record_close_reason(err);
    del(mgr->handle());
  }
  return !mgr->closed();
}

// -- Manager removal ----------------------------------------------------------

void multiplexer_base::del(net::socket handle) {
  const auto it = managers_.find(handle.id);
  if (it == managers_.end()) {
    return;
  }
  // Keeps the manager alive until its handle_close returned
  const manager_base_ptr mgr = std::move(it->second);
  // The id may be reused by the next socket, which must not get these timeouts
  std::erase_if(timeouts_, [id = handle.id](const timeout_entry& entry) {
    return entry.handle() == id;
  });
  managers_.erase(it);
  num_managers_ = managers_.size();
  if (shutting_down_ && managers_.empty()) {
    running_ = false;
  }
  if (!mgr->close_reason_) {
    mgr->close_reason_ = error::closed_by_application;
  }
  mgr->closed_ = true;
  mgr->mask_ = operation::none;
  mgr->handle_close(mgr->close_reason_);
}

void multiplexer_base::handle_result(manager_base& mgr,
                                     manager_result res,
                                     operation op) {
  if (mgr.closed()) {
    return;
  }
  switch (res) {
    case manager_result::ok:
    case manager_result::temporary_error: // The manager retries by itself
      break;
    case manager_result::done:
      disable(mgr, op, true);
      break;
    case manager_result::error:
      merge_error_default(mgr.close_reason_);
      del(mgr.handle());
      break;
  }
}

// -- Error handling -----------------------------------------------------------

void multiplexer_base::handle_error([[maybe_unused]] std::error_code err) {
  LOG_ERROR(err.message());
  shutdown();
}

} // namespace net::detail
