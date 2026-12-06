/**
 *  @author    Jakob Otto
 *  @file      detail/epoll_multiplexer.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#if defined(__linux__)

#  include "net/detail/epoll_multiplexer.hpp"

#  include "net/detail/event_handler.hpp"

#  include "net/error.hpp"
#  include "net/manager_result.hpp"
#  include "net/operation.hpp"
#  include "net/socket/socket.hpp"

#  include "util/binary_serializer.hpp"
#  include "util/byte_span.hpp"
#  include "util/config.hpp"
#  include "util/intrusive_ptr.hpp"
#  include "util/logger.hpp"

#  include <algorithm>
#  include <cerrno>
#  include <chrono>
#  include <tuple>
#  include <unistd.h>
#  include <utility>

namespace net::detail {

epoll_multiplexer::~epoll_multiplexer() {
  LOG_TRACE();
  ::close(mpx_fd_);
}

std::error_code epoll_multiplexer::init(manager_factory factory,
                                        const util::config& cfg) {
  LOG_TRACE();
  if (initialized_) {
    return error::already_initialized;
  }
  LOG_DEBUG("initializing epoll epoll_multiplexer");
  set_thread_id(std::this_thread::get_id());
  mpx_fd_ = epoll_create1(EPOLL_CLOEXEC);
  if (mpx_fd_ < 0) {
    const std::error_code err{errno, std::system_category()};
    LOG_ERROR("Creating epoll fd failed: ", err.message());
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

  set_thread_id();
  return {};
}

using std::chrono::milliseconds;
using std::chrono::steady_clock;
using std::chrono::time_point_cast;

// -- Interface functions ------------------------------------------------------

void epoll_multiplexer::add(manager_base_ptr mgr, operation initial) {
  if (!is_multiplexer_thread()) {
    LOG_DEBUG("Requesting to add socket_manager with ",
              NET_ARG2("id", mgr->handle().id),
              " for ",
              NET_ARG(initial));
    write_to_pipe(pollset_opcode::add, mgr.release(), initial);
    return;
  }
  if (drop_if_shutting_down(*mgr)) {
    return;
  }
  mgr->mask_set(initial);
  if (auto err = mod(mgr->handle().id, EPOLL_CTL_ADD, mgr->mask())) {
    LOG_ERROR("Could not register manager with ",
              NET_ARG2("id", mgr->handle().id),
              ": ",
              err.message());
    return;
  }
  // The initial operations are already registered with the handle
  std::ignore = insert_and_init(mgr);
}

void epoll_multiplexer::enable(manager_base& mgr, operation op) {
  if (!mgr.mask_add(op)) {
    return;
  }
  if (auto err = mod(mgr.handle().id, EPOLL_CTL_MOD, mgr.mask())) {
    record_close_reason(mgr, err);
    del(mgr.handle());
  }
}

void epoll_multiplexer::disable(manager_base& mgr, operation op, bool remove) {
  if (!mgr.mask_del(op)) {
    return;
  }
  if (auto err = mod(mgr.handle().id, EPOLL_CTL_MOD, mgr.mask())) {
    record_close_reason(mgr, err);
    del(mgr.handle());
    return;
  }
  if (remove && (mgr.mask() == operation::none)) {
    del(mgr.handle());
  }
}

void epoll_multiplexer::del(socket handle) {
  if (manager(handle) == nullptr) {
    return;
  }
  if ([[maybe_unused]] auto err
      = mod(handle.id, EPOLL_CTL_DEL, operation::none)) {
    LOG_DEBUG("Could not unregister ",
              NET_ARG2("socket", handle.id),
              ": ",
              err.message());
  }
  multiplexer_base::del(handle);
}

std::error_code epoll_multiplexer::mod(int fd, int op, operation events) {
  static const auto to_epoll_flag = [](net::operation op) -> uint32_t {
    switch (op) {
      case net::operation::none:
        return 0;
      case net::operation::read:
        return EPOLLIN;
      case net::operation::write:
        return EPOLLOUT;
      case net::operation::read_write:
        return (EPOLLIN | EPOLLOUT);
      default:
        return 0;
    }
  };
  epoll_event event{};
  event.events = to_epoll_flag(events);
  event.data.fd = fd;
  if (epoll_ctl(mpx_fd_, op, fd, &event) < 0) {
    return {errno, std::system_category()};
  }
  return {};
}

std::error_code epoll_multiplexer::poll_once(bool blocking) {
  // Calculate the timeout value for the epoll call
  int timeout = blocking ? -1 : 0;
  if (blocking && current_timeout_.has_value()) {
    const auto now = steady_clock::now();
    if (now >= *current_timeout_) {
      timeout = 0;
    } else {
      const auto diff = (*current_timeout_ - now);
      const auto ms = std::chrono::ceil<std::chrono::milliseconds>(diff);
      timeout = static_cast<int>(std::max(std::int64_t{0}, ms.count()));
    }
  }

  // Poll for events on the reqistered sockets
  auto num_events = epoll_wait(
    mpx_fd_, pollset_.data(), static_cast<int>(pollset_.size()), timeout);
  // Check for errors
  if (num_events < 0) {
    if (errno == EINTR) {
      return {};
    }
    const std::error_code err{errno, std::system_category()};
    LOG_ERROR("epoll_wait failed: ", err.message());
    return err;
  }
  // Handle all timeouts and io-events that have been registered
  handle_timeouts();
  handle_events(event_span(pollset_.data(), static_cast<size_t>(num_events)));
  return {};
}

void epoll_multiplexer::handle_events(event_span events) {
  for (auto& event : events) {
    const socket handle{event.data.fd};
    // Keeps the manager alive, as it may be removed while handling
    const event_handler_ptr mgr{manager<event_handler>(handle)};
    if (!mgr) {
      LOG_DEBUG("Ignoring event of removed ", NET_ARG2("socket", handle.id));
      continue;
    }
    const auto has_io = ((event.events & (EPOLLIN | EPOLLOUT)) != 0);
    if (!has_io && ((event.events & (EPOLLHUP | EPOLLERR)) != 0)) {
      // Only sockets have a pending error, e.g., not the pipe of the updater
      auto reason = ((event.events & EPOLLERR) != 0) ? pending_error(handle)
                                                     : std::error_code{};
      if (!reason) {
        reason = error::peer_closed;
      }
      LOG_DEBUG(
        "Hangup on ", NET_ARG2("socket", handle.id), ": ", reason.message());
      record_close_reason(*mgr, reason);
      del(handle);
      continue;
    }
    if ((event.events & EPOLLIN) == EPOLLIN) {
      handle_result(*mgr, mgr->handle_read_event(), operation::read);
    }
    if (((event.events & EPOLLOUT) == EPOLLOUT) && !mgr->closed()
        && mgr->mask_contains(operation::write)) {
      handle_result(*mgr, mgr->handle_write_event(), operation::write);
    }
  }
}

} // namespace net::detail

#endif
