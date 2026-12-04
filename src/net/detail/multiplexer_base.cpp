/**
 *  @author    Jakob Otto
 *  @file      multiplexer_base.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/detail/multiplexer_base.hpp"

#include "net/detail/event_handler.hpp"
#include "net/detail/pollset_updater.hpp"

#include "net/socket/tcp_accept_socket.hpp"

#include "net/ip/v4_address.hpp"
#include "net/ip/v4_endpoint.hpp"

#include "util/config.hpp"
#include "util/error_or.hpp"
#include "util/logger.hpp"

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
    auto it = managers_.begin();
    while (it != managers_.end()) {
      auto& mgr = it->second;
      if (mgr->handle() != pipe_reader_) {
        disable(*mgr, (operation::read_accept), false);
        if (mgr->mask() == operation::none) {
          it = del(it);
        } else {
          ++it;
        }
      } else {
        ++it;
      }
    }
    close(pipe_writer_);
    pipe_writer_ = pipe_socket{};
  } else if (!shutting_down_) {
    LOG_DEBUG("requesting multiplexer shutdown");
    auto res = write_to_pipe(pollset_opcode::shutdown, nullptr,
                             operation::none);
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
  LOG_DEBUG("Setting timeout ", current_timeout_id_, " on ",
            NET_ARG2("mgr", mgr.handle().id));
  timeouts_.emplace(mgr.handle().id, when, current_timeout_id_);
  current_timeout_ = current_timeout_ ? std::min(when, *current_timeout_)
                                      : when;
  return current_timeout_id_++;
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

// -- Manager removal ----------------------------------------------------------

void multiplexer_base::del(net::socket handle) {
  if (const auto it = managers_.find(handle.id); it != managers_.end()) {
    multiplexer_base::del(it);
  }
}

multiplexer_base::manager_map::iterator
multiplexer_base::del(manager_map::iterator it) {
  // The id may be reused by the next socket, which must not get these timeouts
  std::erase_if(timeouts_, [id = it->first](const timeout_entry& entry) {
    return entry.handle() == id;
  });
  const auto next = managers_.erase(it);
  num_managers_ = managers_.size();
  if (shutting_down_ && managers_.empty()) {
    running_ = false;
  }
  return next;
}

// -- Error handling -----------------------------------------------------------

void multiplexer_base::handle_error([[maybe_unused]] util::error err) {
  LOG_ERROR(err);
  shutdown();
}

} // namespace net::detail
