/**
 *  @author    Jakob Otto
 *  @file      detail/kqueue_multiplexer.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#if defined(__APPLE__)

#  include "net/detail/kqueue_multiplexer.hpp"

#  include "net/detail/acceptor.hpp"
#  include "net/detail/pollset_updater.hpp"

#  include "net/ip/v4_address.hpp"
#  include "net/ip/v4_endpoint.hpp"
#  include "net/manager_result.hpp"
#  include "net/operation.hpp"
#  include "net/socket/pipe_socket.hpp"
#  include "net/socket/tcp_accept_socket.hpp"

#  include "util/binary_serializer.hpp"
#  include "util/byte_span.hpp"
#  include "util/config.hpp"
#  include "util/intrusive_ptr.hpp"
#  include "util/logger.hpp"

#  include <algorithm>
#  include <array>
#  include <cerrno>
#  include <cstdint>
#  include <iostream>
#  include <span>
#  include <unistd.h>
#  include <utility>

namespace net::detail {

kqueue_multiplexer::~kqueue_multiplexer() {
  LOG_TRACE();
  ::close(mpx_fd_);
}

std::error_code kqueue_multiplexer::init(manager_factory factory,
                                         const util::config& cfg) {
  LOG_TRACE();
  if (initialized_) {
    return error::already_initialized;
  }
  LOG_DEBUG("initializing kqueue kqueue_multiplexer");
  set_thread_id(std::this_thread::get_id());
  mpx_fd_ = ::kqueue();
  if (mpx_fd_ < 0) {
    const std::error_code err{errno, std::system_category()};
    LOG_ERROR("Creating kqueue fd failed: ", err.message());
    return err;
  }
  LOG_DEBUG("Created ", NET_ARG(mpx_fd_));

  // TODO how to fix this sequence problem?
  if (auto err = multiplexer_base::init<event_handler>(
        [factory = std::move(factory), this](net::socket handle)
          -> manager_base_ptr { return factory(handle, this); },
        cfg)) {
    return err;
  }

  // Handles the updates to kqueue
  if (auto err = poll_once(false)) {
    return err;
  }

  set_thread_id();
  return {};
}

void kqueue_multiplexer::add(manager_base_ptr mgr, operation initial) {
  LOG_TRACE();
  if (is_multiplexer_thread()) {
    if (drop_if_shutting_down(*mgr)) {
      return;
    }
    LOG_DEBUG("Adding socket_manager with ",
              NET_ARG2("id", mgr->handle().id),
              " for ",
              NET_ARG(initial));
    // Add the mgr to the pollset for both reading and writing and enable it for
    // the initial operations after initializing it
    mod(mgr->handle().id, (EV_ADD | EV_DISABLE), operation::read_write);
    if (insert_and_init(mgr)) {
      enable(*mgr, initial);
    }
  } else {
    LOG_DEBUG("Requesting to add socket_manager with ",
              NET_ARG2("id", mgr->handle().id),
              " for ",
              NET_ARG(initial));
    mgr->ref();
    write_to_pipe(pollset_opcode::add, mgr.get(), initial);
  }
}

void kqueue_multiplexer::enable(manager_base& mgr, operation op) {
  LOG_TRACE();
  LOG_DEBUG("Enabling mgr with ",
            NET_ARG2("id", mgr.handle().id),
            " registered for ",
            NET_ARG2("mask", to_string(mgr.mask())),
            " for ",
            NET_ARG2("new_event", to_string(op)));
  if (!mgr.mask_add(op)) {
    return;
  }
  mod(mgr.handle().id, EV_ENABLE, mgr.mask());
}

void kqueue_multiplexer::disable(manager_base& mgr, operation op, bool remove) {
  LOG_TRACE();
  LOG_DEBUG("Disabling mgr with ",
            NET_ARG2("id", mgr.handle().id),
            " registered for ",
            NET_ARG2("mask", to_string(mgr.mask())),
            " for ",
            NET_ARG2("event", to_string(op)));
  if (!mgr.mask_del(op)) {
    return;
  }
  mod(mgr.handle().id, EV_DISABLE, op);
  if (remove && mgr.mask() == operation::none) {
    del(mgr.handle());
  }
}

void kqueue_multiplexer::del(socket handle) {
  LOG_TRACE();
  if (manager(handle) == nullptr) {
    return;
  }
  LOG_DEBUG("Deleting mgr with ", NET_ARG2("id", handle.id));
  const auto ident = static_cast<std::uintptr_t>(handle.id);
  std::erase_if(update_cache_, [ident](const event_type& event) {
    return event.ident == ident;
  });
  // Deleting the filters later would fail once the socket is closed, and
  // enough failures abort the next poll. EV_RECEIPT attempts every change and
  // reports the result of each one instead of pending events.
  const auto delete_filter = [&handle](std::int16_t filter) {
    event_type change;
    EV_SET(&change, handle.id, filter, EV_DELETE | EV_RECEIPT, 0, 0, nullptr);
    return change;
  };
  const std::array changes{delete_filter(EVFILT_READ),
                           delete_filter(EVFILT_WRITE)};
  std::array<event_type, 2> receipts;
  const timespec no_wait{0, 0};
  const auto num_receipts = kevent(mpx_fd_,
                                   changes.data(),
                                   static_cast<int>(changes.size()),
                                   receipts.data(),
                                   static_cast<int>(receipts.size()),
                                   &no_wait);
  if (num_receipts < 0) {
    LOG_DEBUG("Could not unregister ",
              NET_ARG2("socket", handle.id),
              ": ",
              std::error_code(errno, std::system_category()).message());
  }
  for (const auto& receipt : std::span{receipts}.first(
         static_cast<std::size_t>(std::max(num_receipts, 0)))) {
    // Filters that were never added report ENOENT, which is harmless
    if (receipt.data != 0) {
      LOG_DEBUG("Could not delete filter ",
                receipt.filter,
                " of ",
                NET_ARG2("socket", handle.id),
                ": ",
                std::error_code(static_cast<int>(receipt.data),
                                std::system_category())
                  .message());
    }
  }
  multiplexer_base::del(handle);
}

void kqueue_multiplexer::mod(int fd, int op, operation events) {
  LOG_TRACE();
  LOG_DEBUG("Modifying mgr with ",
            NET_ARG2("id", fd),
            ", ",
            NET_ARG(op),
            ", for ",
            NET_ARG2("events", to_string(events)));
  // kqueue uses separate filters for reading and writing
  const auto push = [&](std::int16_t filter) {
    event_type event;
    EV_SET(&event, fd, filter, op, 0, 0, nullptr);
    update_cache_.push_back(event);
  };
  if (contains(events, operation::read)) {
    push(EVFILT_READ);
  }
  if (contains(events, operation::write)) {
    push(EVFILT_WRITE);
  }
}

std::error_code kqueue_multiplexer::poll_once(bool blocking) {
  using namespace std::chrono;
  LOG_TRACE();
  // Calculate the timeout value for the kqueue call
  timespec timeout{0, 0};
  if (blocking && current_timeout_.has_value()) {
    const auto now = steady_clock::now();
    const auto timeout_passed
      = (current_timeout_.has_value() ? (now > *current_timeout_) : false);
    if (!timeout_passed) {
      const auto diff = (*current_timeout_ - now);
      const auto secs = duration_cast<seconds>(diff);
      timeout = {secs.count(), duration_cast<nanoseconds>(diff - secs).count()};
    }
  }

  LOG_DEBUG("kevent ",
            NET_ARG(blocking),
            ", timeout={",
            timeout.tv_sec,
            "s,",
            timeout.tv_nsec,
            "ns}");

  // Pass nullptr only when blocking indefinitely (no timeout set)
  // Otherwise pass &timeout: either {0, 0} for non-blocking/passed timeout or
  // actual timeout
  const auto* timeout_ptr = (blocking && !current_timeout_) ? nullptr
                                                            : &timeout;
  const int num_events = kevent(mpx_fd_,
                                update_cache_.data(),
                                static_cast<int>(update_cache_.size()),
                                pollset_.data(),
                                static_cast<int>(pollset_.size()),
                                timeout_ptr);

  update_cache_.clear();
  // Check for errors
  if (num_events < 0) {
    if (errno == EINTR) {
      return {};
    }
    const std::error_code err{errno, std::system_category()};
    LOG_ERROR("kevent failed: ", err.message());
    return err;
  }
  // Handle all timeouts and io-events that have been registered
  handle_timeouts();
  handle_events(event_span(pollset_.data(), static_cast<size_t>(num_events)));
  return {};
}

void kqueue_multiplexer::handle_events(event_span events) {
  LOG_TRACE();
  LOG_DEBUG("Handling ", events.size(), " I/O events");
  for (const auto& event : events) {
    const auto handle = socket{static_cast<net::socket_id>(event.ident)};
    // Keeps the manager alive, as it may be removed while handling
    const event_handler_ptr mgr{manager<event_handler>(handle)};
    if (!mgr) {
      LOG_DEBUG("Ignoring event of removed ", NET_ARG2("socket", handle.id));
      continue;
    }
    if ((event.flags & EV_ERROR) != 0) {
      // Reports a failed change of the pollset, e.g., registering the socket
      const std::error_code err{static_cast<int>(event.data),
                                std::system_category()};
      LOG_DEBUG(
        "EV_ERROR on ", NET_ARG2("handle", handle.id), ": ", err.message());
      if (err) {
        record_close_reason(*mgr, err);
        del(handle);
      }
      continue;
    }
    // EV_EOF needs no special handling: There may still be data to read, and
    // the handlers notice the disconnect when reading or writing.
    switch (event.filter) {
      case EVFILT_READ:
        LOG_DEBUG("Handling EVFILT_READ on manager with ",
                  NET_ARG2("id", handle.id));
        handle_result(*mgr, mgr->handle_read_event(), operation::read);
        break;
      case EVFILT_WRITE:
        LOG_DEBUG("Handling EVFILT_WRITE on manager with ",
                  NET_ARG2("id", handle.id));
        handle_result(*mgr, mgr->handle_write_event(), operation::write);
        break;
      default:
        LOG_WARNING("Event filter unknown");
        break;
    }
  }
}

} // namespace net::detail

#endif
