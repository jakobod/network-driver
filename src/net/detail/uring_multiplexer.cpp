/**
 *  @author    Jakob Otto
 *  @file      uring_multiplexer.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released
 under
 *             the GNU GPL3 License.
 */

#if defined(LIB_NET_URING)

#  include "net/detail/uring_multiplexer.hpp"

#  include "net/socket/socket.hpp"
#  include "net/socket/tcp_accept_socket.hpp"

#  include "net/error.hpp"
#  include "net/ip/v4_address.hpp"
#  include "net/ip/v4_endpoint.hpp"
#  include "net/manager_result.hpp"
#  include "net/operation.hpp"

#  include "util/assert.hpp"
#  include "util/binary_serializer.hpp"
#  include "util/byte_span.hpp"
#  include "util/config.hpp"
#  include "util/intrusive_ptr.hpp"
#  include "util/logger.hpp"

#  include <algorithm>
#  include <cerrno>
#  include <csignal>
#  include <cstring>
#  include <iostream>
#  include <poll.h>
#  include <sys/socket.h>
#  include <unistd.h>
#  include <utility>
#  include <vector>

namespace {

/// Managers are only registered for reading/writing, polling is part of that
net::operation to_registered_operation(net::operation op) {
  switch (op) {
    case net::operation::poll_read:
      return net::operation::read;
    case net::operation::poll_write:
      return net::operation::write;
    default:
      return op;
  }
}

} // namespace

namespace net::detail {

uring_multiplexer::~uring_multiplexer() {
  LOG_TRACE();
  if (initialized_) {
    io_uring_queue_exit(&uring_);
  }
}

std::error_code uring_multiplexer::init(manager_factory factory,
                                        const util::config& cfg) {
  LOG_TRACE();
  if (initialized_) {
    return error::already_initialized;
  }
  LOG_DEBUG("initializing uring_multiplexer");
  set_thread_id(std::this_thread::get_id());

  if (auto res = io_uring_queue_init(max_uring_depth, &uring_, 0); res < 0) {
    fprintf(stderr, "io_uring_queue_init failed: %s\n", strerror(-res));
    return {-res, std::system_category()};
  }
  LOG_DEBUG("Created io_uring with depth ", NET_ARG(max_uring_depth));

  // TODO how to fix this sequence problem?
  if (auto err = multiplexer_base::init<uring_manager>(
        [factory = std::move(factory), this](net::socket handle)
          -> manager_base_ptr { return factory(handle, this); },
        cfg)) {
    return err;
  }

  set_thread_id();
  return {};
}

// -- IO Operation submission --------------------------------------------------

io_uring_sqe* uring_multiplexer::prepare_submission(uring_manager_ptr mgr,
                                                    operation op) {
  auto* sqe = io_uring_get_sqe(&uring_);
  if (!sqe) {
    // The submission queue is full, flush it to make some space
    io_uring_submit(&uring_);
    sqe = io_uring_get_sqe(&uring_);
  }
  if (sqe) {
    io_uring_sqe_set_data64(sqe, current_submission_id_);
    submissions_.emplace(current_submission_id_,
                         submission{std::move(mgr), op});
  }
  return sqe;
}

std::pair<bool, uint64_t> uring_multiplexer::submit_accept(uring_manager& mgr,
                                                           bool multishot) {
  if (auto* sqe = prepare_submission(as_intrusive_ptr(mgr),
                                     operation::accept)) {
    if (multishot) [[unlikely]] {
      io_uring_prep_multishot_accept(sqe, mgr.handle().id, nullptr, nullptr, 0);
    } else [[likely]] {
      io_uring_prep_accept(sqe, mgr.handle().id, nullptr, nullptr, 0);
    }
    return {true, current_submission_id_++};
  }
  return {false, 0};
}

std::pair<bool, uint64_t>
uring_multiplexer::submit_poll_read(uring_manager& mgr, bool multishot) {
  if (auto* sqe = prepare_submission(as_intrusive_ptr(mgr),
                                     operation::poll_read)) {
    if (multishot) [[unlikely]] {
      io_uring_prep_poll_multishot(sqe, mgr.handle().id, POLLIN);
    } else [[likely]] {
      io_uring_prep_poll_add(sqe, mgr.handle().id, POLLIN);
    }
    return {true, current_submission_id_++};
  }
  return {false, 0};
}

std::pair<bool, uint64_t>
uring_multiplexer::submit_poll_write(uring_manager& mgr, bool multishot) {
  if (auto* sqe = prepare_submission(as_intrusive_ptr(mgr),
                                     operation::poll_write)) {
    if (multishot) [[unlikely]] {
      io_uring_prep_poll_multishot(sqe, mgr.handle().id, POLLOUT);
    } else [[likely]] {
      io_uring_prep_poll_add(sqe, mgr.handle().id, POLLOUT);
    }
    return {true, current_submission_id_++};
  }
  return {false, 0};
}

std::pair<bool, uint64_t>
uring_multiplexer::submit_read(uring_manager& mgr,
                               util::byte_span read_buffer) {
  if (auto* sqe = prepare_submission(as_intrusive_ptr(mgr), operation::read)) {
    io_uring_prep_read(sqe,
                       mgr.handle().id,
                       static_cast<void*>(read_buffer.data()),
                       read_buffer.size(),
                       0);
    return {true, current_submission_id_++};
  }
  return {false, 0};
}

std::pair<bool, uint64_t>
uring_multiplexer::submit_write(uring_manager& mgr,
                                util::byte_span write_buffer) {
  if (auto* sqe = prepare_submission(as_intrusive_ptr(mgr), operation::write)) {
    io_uring_prep_write(sqe,
                        mgr.handle().id,
                        static_cast<void*>(write_buffer.data()),
                        write_buffer.size(),
                        0);
    return {true, current_submission_id_++};
  }
  return {false, 0};
}

std::pair<bool, uint64_t>
uring_multiplexer::submit_readv(uring_manager& mgr,
                                std::span<iovec> read_vecs) {
  if (auto* sqe = prepare_submission(as_intrusive_ptr(mgr), operation::read)) {
    io_uring_prep_readv(
      sqe, mgr.handle().id, read_vecs.data(), read_vecs.size(), 0);
    return {true, current_submission_id_++};
  }
  return {false, 0};
}

std::pair<bool, uint64_t>
uring_multiplexer::submit_writev(uring_manager& mgr,
                                 std::span<iovec> write_vecs) {
  if (auto* sqe = prepare_submission(as_intrusive_ptr(mgr), operation::write)) {
    io_uring_prep_writev(
      sqe, mgr.handle().id, write_vecs.data(), write_vecs.size(), 0);
    return {true, current_submission_id_++};
  }
  return {false, 0};
}

std::pair<bool, uint64_t> uring_multiplexer::submit_recvmsg(uring_manager& mgr,
                                                            msghdr& read_msghdr,
                                                            bool multishot) {
  if (auto* sqe = prepare_submission(as_intrusive_ptr(mgr), operation::read)) {
    if (multishot) [[unlikely]] {
      io_uring_prep_recvmsg_multishot(sqe, mgr.handle().id, &read_msghdr, 0);
    } else [[likely]] {
      io_uring_prep_recvmsg(sqe, mgr.handle().id, &read_msghdr, 0);
    }
    return {true, current_submission_id_++};
  }
  return {false, 0};
}

std::pair<bool, uint64_t>
uring_multiplexer::submit_sendmsg(uring_manager& mgr, msghdr& write_msghdr) {
  if (auto* sqe = prepare_submission(as_intrusive_ptr(mgr), operation::write)) {
    io_uring_prep_sendmsg(sqe, mgr.handle().id, &write_msghdr, 0);
    return {true, current_submission_id_++};
  }
  return {false, 0};
}

bool uring_multiplexer::submit_cancel(uring_manager& mgr,
                                      std::uint64_t submission_id) {
  if (auto* sqe = prepare_submission(as_intrusive_ptr(mgr), operation::none)) {
    io_uring_prep_cancel64(sqe, submission_id, 0);
    ++current_submission_id_;
    return true;
  }
  return false;
}

// -- Interface functions ------------------------------------------------------

void uring_multiplexer::add(manager_base_ptr mgr, operation initial) {
  LOG_TRACE();
  if (is_multiplexer_thread()) {
    if (drop_if_shutting_down(*mgr)) {
      return;
    }
    LOG_DEBUG("Adding socket_manager with ",
              NET_ARG2("id", mgr->handle().id),
              " for ",
              NET_ARG(initial));
    if (insert_and_init(mgr)) {
      enable(*mgr, initial);
    }
  } else {
    LOG_DEBUG("Requesting to add socket_manager with ",
              NET_ARG2("id", mgr->handle().id),
              " for ",
              NET_ARG(initial));
    write_to_pipe(pollset_opcode::add, mgr.release(), initial);
  }
}

void uring_multiplexer::enable(manager_base& mgr, operation op) {
  LOG_TRACE();
  LOG_DEBUG("Enabling mgr with ",
            NET_ARG2("id", mgr.handle().id),
            " registered for ",
            NET_ARG2("mask", to_string(mgr.mask())),
            " for ",
            NET_ARG2("new_event", to_string(op)));
  auto& uring_mgr = static_cast<uring_manager&>(mgr);
  if (!uring_mgr.mask_add(op)) {
    return;
  }
  const auto enable_res = uring_mgr.enable(op);
  if (uring_mgr.closed()) {
    return; // Removed while enabling
  }
  switch (enable_res) {
    case manager_result::ok:
      break;
    case manager_result::done:
    case manager_result::temporary_error:
      uring_mgr.mask_del(op);
      break;
    case manager_result::error:
      uring_mgr.mask_del(op);
      record_close_reason(uring_mgr, error::submission_failed);
      del(uring_mgr.handle());
      break;
  }
}

void uring_multiplexer::disable(manager_base& mgr, operation op, bool remove) {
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
  if (remove && (mgr.mask() == operation::none)) {
    del(mgr.handle());
  }
}

void uring_multiplexer::del(socket handle) {
  LOG_TRACE();
  auto* mgr = manager<uring_manager>(handle);
  if (mgr == nullptr) {
    return;
  }
  // Collected first, as each cancellation is a submission of its own
  std::vector<std::uint64_t> outstanding;
  for (const auto& [id, sub] : submissions_) {
    if (sub.mgr.get() == mgr) {
      outstanding.push_back(id);
    }
  }
  for (const auto id : outstanding) {
    if (!submit_cancel(*mgr, id)) {
      LOG_WARNING("Could not cancel submission ",
                  NET_ARG(id),
                  " of ",
                  NET_ARG2("socket", handle.id));
    }
  }
  multiplexer_base::del(handle);
}

std::error_code uring_multiplexer::poll_once(bool blocking) {
  using namespace std::chrono;
  LOG_TRACE();

  // Submit any pending operations
  int submit_res = io_uring_submit(&uring_);
  if (submit_res < 0) {
    const std::error_code err{-submit_res, std::system_category()};
    LOG_ERROR("io_uring_submit failed: ", err.message());
    return err;
  }
  LOG_DEBUG("Submitted ", submit_res, " operations to io_uring");

  // Calculate the timeout value for the wait call
  __kernel_timespec timeout{0, 0};
  if (blocking && current_timeout_) {
    const auto diff = std::max(steady_clock::duration{0},
                               *current_timeout_ - steady_clock::now());
    const auto secs = duration_cast<seconds>(diff);
    timeout.tv_sec = secs.count();
    timeout.tv_nsec = duration_cast<nanoseconds>(diff - secs).count();
  }

  // Pass nullptr only when blocking indefinitely (no timeout set)
  // Otherwise pass &timeout: either {0, 0} for non-blocking/passed timeout or
  // actual timeout
  auto* timeout_ptr = (blocking && !current_timeout_) ? nullptr : &timeout;
  // Wait for completion events with timeout
  io_uring_cqe* cqe = nullptr;
  int ret = io_uring_wait_cqe_timeout(&uring_, &cqe, timeout_ptr);

  if (ret < 0 && ret != -ETIME && ret != -EINTR) {
    const std::error_code err{-ret, std::system_category()};
    LOG_ERROR("io_uring_wait_cqe_timeout failed: ", err.message());
    return err;
  }

  // Handle all timeouts and io-events that have been registered
  handle_timeouts();
  handle_events();
  return {};
}

void uring_multiplexer::handle_events() {
  LOG_TRACE();
  io_uring_cqe* cqe;
  unsigned head;
  unsigned count = 0;

  // Iterate through all available completion events
  io_uring_for_each_cqe(&uring_, head, cqe) {
    ++count;
    const auto id = io_uring_cqe_get_data64(cqe);
    const auto it = submissions_.find(id);
    if (it == submissions_.end()) {
      LOG_ERROR("Received CQE for unknown submission");
      continue;
    }
    // Copied, as handling the completion may add further submissions
    const auto [mgr, op] = it->second;
    if ((cqe->flags & IORING_CQE_F_MORE) == 0) {
      submissions_.erase(it);
    }
    if (mgr->closed()) {
      LOG_DEBUG("Dropping CQE of closed manager with ",
                NET_ARG2("id", mgr->handle().id),
                " res=",
                cqe->res);
      continue;
    }

    LOG_DEBUG("Handling CQE for fd=",
              mgr->handle().id,
              " op=",
              to_string(op),
              " res=",
              cqe->res);

    // io_uring does not set errno, which is used for classifying the errors
    if (cqe->res < 0) {
      errno = -cqe->res;
    }
    handle_result(*mgr,
                  mgr->handle_completion(op, cqe->res, id),
                  to_registered_operation(op));
  }

  // Mark all CQEs as consumed
  io_uring_cq_advance(&uring_, count);
}

std::expected<uring_multiplexer_ptr, std::error_code>
make_uring_multiplexer(uring_multiplexer::manager_factory factory,
                       const util::config& cfg) {
  LOG_TRACE();
  auto mpx = std::make_shared<uring_multiplexer>();
  if (auto err = mpx->init(std::move(factory), cfg)) {
    return std::unexpected{err};
  }
  return mpx;
}

} // namespace net::detail

#endif
