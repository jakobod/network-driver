/**
 *  @author    Jakob Otto
 *  @file      stream_transport.hpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#pragma once

#include "net/fwd.hpp"

#include "net/detail/event_handler.hpp"
#include "net/detail/layered_transport.hpp"
#include "net/detail/multiplexer_base.hpp"
#include "net/detail/transport_base.hpp"
#if defined(LIB_NET_URING)
#  include "net/detail/uring_manager.hpp"
#  include "net/detail/uring_multiplexer.hpp"
#endif

#include "net/error.hpp"
#include "net/manager_result.hpp"
#include "net/receive_policy.hpp"
#include "net/socket/stream_socket.hpp"

#include "util/assert.hpp"
#include "util/config.hpp"
#include "util/logger.hpp"

#include <algorithm>
#include <climits>
#include <span>
#include <sys/uio.h>
#include <system_error>
#include <utility>
#include <vector>

namespace net::detail {

// -- stream_transport_base implementation -------------------------------------

/// @brief Layered stream (TCP) transport implementation.
/// Provides a transport layer for stream-based protocols (TCP) with
/// buffer management for reading and writing. Supports layering other
/// protocol handlers on top through the NextLayer template parameter.
/// @tparam NextLayer The upper protocol layer to stack on this transport.
template <class ManagerBase, class NextLayer>
class stream_transport_base
  : public layered_transport<stream_transport_base<ManagerBase, NextLayer>,
                             ManagerBase,
                             NextLayer> {
  using layered_base
    = layered_transport<stream_transport_base, ManagerBase, NextLayer>;

public:
  /// @brief Constructs a stream transport layer.
  /// @param handle The stream socket for this connection.
  /// @param mpx The multiplexer managing this socket.
  /// @param xs Constructor arguments forwarded to NextLayer.
  template <class... Ts>
  stream_transport_base(stream_socket handle,
                        detail::multiplexer_base* mpx,
                        Ts&&... xs)
    : layered_base{handle, mpx, std::forward<Ts>(xs)...} {
    LOG_DEBUG("Creating stream_transport with ", NET_ARG2("id", handle.id));
  }

  // -- transport_base API -----------------------------------------------------

  void configure_next_read(receive_policy policy) noexcept override {
    LOG_DEBUG("Configuring next read on ",
              NET_ARG2("socket", manager_base::handle().id),
              ": ",
              NET_ARG(min_read_size_),
              ", ",
              NET_ARG2("max_read_size_", policy.max_size));
    received_ = 0;
    min_read_size_ = policy.min_size;
    read_buffer_.resize(policy.max_size);
  }

  // -- stream_transport specific API ------------------------------------------

  void enqueue(util::byte_buffer&& bytes) {
    if (bytes.empty()) {
      return; // Writing zero bytes would never complete
    }
    iovecs_.emplace_back(bytes.data(), bytes.size());
    num_enqueued_bytes_ += bytes.size();
    write_queue_.push_back(std::move(bytes));
    manager_base::register_writing();
  }

  void enqueue(util::const_byte_span bytes) {
    auto buf = transport_base::get_buffer();
    buf.insert(buf.end(), bytes.begin(), bytes.end());
    enqueue(std::move(buf));
  }

protected:
  /// @brief Handles the result of reading from the socket into read_buffer().
  /// @param read_res The number of bytes read, 0 if the peer closed the
  /// connection, negative on failure.
  /// @param err The error of a failed read, {} otherwise.
  /// @return The verdict for the multiplexer.
  manager_result handle_read_result(std::ptrdiff_t read_res,
                                    std::error_code err) {
    if (read_res < 0) {
      return is_temporary(err) ? manager_result::temporary_error
                               : manager_base::fail(err);
    }
    if (read_res == 0) {
      manager_base::record_close_reason(error::peer_closed);
      return manager_result::done;
    }
    LOG_DEBUG("Read ",
              read_res,
              " bytes from ",
              NET_ARG2("socket", manager_base::handle().id));
    received_ += static_cast<std::size_t>(read_res);
    if (received_ >= min_read_size_) {
      const auto consume_result = next_layer_.consume(
        *this, util::const_byte_span{read_buffer_.data(), received_});
      if (manager_base::closed() || (consume_result == manager_result::error)) {
        return manager_result::error;
      }
      received_ = 0;
    }
    return manager_result::ok;
  }

  /// @brief Handles the result of writing iovecs() to the socket.
  /// @param write_res The number of bytes written, negative on failure.
  /// @param err The error of a failed write, {} otherwise.
  /// @return The verdict for the multiplexer.
  manager_result handle_write_result(std::ptrdiff_t write_res,
                                     std::error_code err) {
    if (write_res < 0) {
      return is_temporary(err) ? manager_result::temporary_error
                               : manager_base::fail(err);
    }
    LOG_DEBUG("Wrote ",
              write_res,
              " bytes to ",
              NET_ARG2("socket", manager_base::handle().id));
    remove_written_data_from_queue(static_cast<std::size_t>(write_res));
    return manager_result::ok;
  }

private:
  void remove_written_data_from_queue(std::size_t num_bytes) {
    if (num_bytes == 0) {
      return;
    }
    num_enqueued_bytes_ -= num_bytes;
    std::size_t num_empty_buffers = 0;
    for (; num_empty_buffers < write_queue_.size(); ++num_empty_buffers) {
      auto& buf = write_queue_[num_empty_buffers];
      if (buf.size() > num_bytes) {
        // Partially written, keep the remainder for the next write
        buf.erase(buf.begin(), buf.begin() + num_bytes);
        iovecs_[num_empty_buffers] = iovec{buf.data(), buf.size()};
        break;
      }
      num_bytes -= buf.size();
      buf.clear();
      // Try to return the buffer to the cache for later use
      transport_base::return_buffer(std::move(buf));
    }
    write_queue_.erase(write_queue_.begin(),
                       write_queue_.begin() + num_empty_buffers);
    iovecs_.erase(iovecs_.begin(), iovecs_.begin() + num_empty_buffers);
  }

public:
  bool done_writing() const noexcept {
    return (write_queue_.empty() && !next_layer_.has_more_data());
  }

  /// @brief Lets the application produce data until the write queue is full.
  /// @return manager_result::error if producing closed the transport,
  /// manager_result::done if nothing is left to write, manager_result::ok
  /// otherwise.
  manager_result fetch_more_data() {
    size_t i = 0;
    while ((num_enqueued_bytes_ < transport_base::max_enqueued_bytes_)
           && (i < transport_base::max_consecutive_fetches_)) {
      if (next_layer_.has_more_data()) {
        next_layer_.produce(*this);
        if (manager_base::closed()) {
          return manager_result::error;
        }
        ++i;
      } else {
        break;
      }
    }
    return done_writing() ? manager_result::done : manager_result::ok;
  }

public:
  /// @brief Returns the buffer space available for reading.
  /// @return A span of the available buffer space.
  util::byte_span read_buffer() noexcept {
    return std::span{read_buffer_.data() + received_,
                     read_buffer_.size() - received_};
  }

  const std::vector<util::byte_buffer>& write_queue() const noexcept {
    return write_queue_;
  }

  /// @brief Returns the iovecs for the next write, limited to what can be
  /// passed to a single call.
  std::span<iovec> iovecs() const noexcept {
    return std::span{iovecs_}.first(
      std::min(iovecs_.size(), std::size_t{IOV_MAX}));
  }

protected:
  using layered_base::next_layer_;

  size_t received_{0};
  size_t written_{0};
  size_t min_read_size_{0};

  size_t num_enqueued_bytes_{0};

  util::byte_buffer read_buffer_;
  mutable std::vector<util::byte_buffer> write_queue_;
  mutable std::vector<iovec> iovecs_;
};

template <class ManagerBase, class NextLayer>
class stream_transport;

/// @brief Specialization for event_handler (epoll/kqueue).
template <class NextLayer>
class stream_transport<event_handler, NextLayer>
  : public stream_transport_base<event_handler, NextLayer> {
  using base = stream_transport_base<event_handler, NextLayer>;

public:
  using base::base;

  /// @brief Handles incoming connection on read event (epoll/kqueue).
  manager_result handle_read_event() override {
    LOG_TRACE();
    LOG_DEBUG("handle read_event on ",
              NET_ARG2("socket", manager_base::handle().id));
    for (size_t i = 0; i < base::max_consecutive_reads_; ++i) {
      const auto read_res = read(manager_base::handle<stream_socket>(),
                                 base::read_buffer());
      const auto err = base::call_error(read_res);
      const auto verdict = base::handle_read_result(read_res, err);
      if (verdict != manager_result::ok) {
        return verdict;
      }
    }
    return manager_result::ok;
  }

  /// @brief Handles incoming connection on read event (epoll/kqueue).
  manager_result handle_write_event() override {
    LOG_TRACE();
    LOG_DEBUG("handle write_event on ",
              NET_ARG2("socket", manager_base::handle().id));

    size_t num_consecutive_writes = 0;
    do {
      // Trigger the next layers to generate some data to write
      if (const auto fetched = base::fetch_more_data();
          fetched != manager_result::ok) {
        return fetched;
      }
      const auto write_res = writev(manager_base::handle<stream_socket>(),
                                    base::iovecs());
      const auto err = base::call_error(write_res);
      const auto verdict = base::handle_write_result(write_res, err);
      if ((verdict == manager_result::error)
          || (verdict == manager_result::temporary_error)) {
        return verdict;
      }
    } while (num_consecutive_writes++ < base::max_consecutive_writes_);
    return base::done_writing() ? manager_result::done : manager_result::ok;
  }
};

template <class NextLayer>
using event_stream_transport = stream_transport<event_handler, NextLayer>;

#if defined(LIB_NET_URING)

/// @brief Specialization for uring_manager (io_uring).
template <class NextLayer>
class stream_transport<uring_manager, NextLayer>
  : public stream_transport_base<uring_manager, NextLayer> {
  using base = stream_transport_base<uring_manager, NextLayer>;

public:
  using base::base;

  /// @brief Submits the first operation for `op`.
  /// For writing, it submits the queued data, or a poll if nothing is queued,
  /// so that the application produces data only once the poll completes, and
  /// never while one of its callbacks enqueues.
  /// @param op operation::read or operation::write.
  /// @return manager_result::ok, or manager_result::error with the close
  /// reason recorded if submitting failed.
  manager_result enable(operation op) override {
    switch (op) {
      case operation::read:
        return submit_read();
      case operation::write:
        if (!base::write_queue_.empty()) {
          return submit_write();
        }
        return uring_manager::submitted(manager_base::mpx<uring_multiplexer>()
                                          ->submit_poll_write(*this)
                                          .first);
      default:
        ASSERT(false, "Stream transport enabled for an unexpected operation");
        return manager_base::fail(
          std::make_error_code(std::errc::operation_not_supported));
    }
  }

  manager_result
  handle_completion(operation op, int res, std::uint64_t) override {
    LOG_TRACE();
    LOG_DEBUG("Handling ",
              NET_ARG(op),
              " with ",
              NET_ARG(res),
              " on ",
              NET_ARG2("handle", manager_base::handle().id));
    const auto err = base::completion_error(res);
    switch (op) {
      case operation::read: {
        const auto verdict = base::handle_read_result(res, err);
        if (verdict == manager_result::temporary_error) {
          return uring_manager::submitted(manager_base::mpx<uring_multiplexer>()
                                            ->submit_poll_read(*this)
                                            .first);
        }
        if (verdict != manager_result::ok) {
          return verdict;
        }
        return submit_read();
      }
      case operation::poll_read:
        return submit_read();

      case operation::write: {
        const auto verdict = base::handle_write_result(res, err);
        if (verdict == manager_result::temporary_error) {
          return uring_manager::submitted(manager_base::mpx<uring_multiplexer>()
                                            ->submit_poll_write(*this)
                                            .first);
        }
        if (verdict != manager_result::ok) {
          return verdict;
        }
        return write_more();
      }
      case operation::poll_write:
        return write_more();

      default:
        ASSERT(false, "Stream transport completed an unexpected operation");
        return manager_base::fail(
          std::make_error_code(std::errc::operation_not_supported));
    }
  }

private:
  manager_result submit_read() {
    return uring_manager::submitted(manager_base::mpx<uring_multiplexer>()
                                      ->submit_read(*this, base::read_buffer())
                                      .first);
  }

  /// Lets the application produce more data and submits what is queued
  manager_result write_more() {
    if (const auto fetched = base::fetch_more_data();
        fetched != manager_result::ok) {
      return fetched;
    }
    return submit_write();
  }

  manager_result submit_write() {
    // Enqueueing more data may reallocate the iovecs before they are submitted
    const auto iovecs = base::iovecs();
    submitted_iovecs_.assign(iovecs.begin(), iovecs.end());
    return uring_manager::submitted(manager_base::mpx<uring_multiplexer>()
                                      ->submit_writev(*this, submitted_iovecs_)
                                      .first);
  }

  std::vector<iovec> submitted_iovecs_;
};

template <class NextLayer>
using uring_stream_transport = stream_transport<uring_manager, NextLayer>;

#endif

} // namespace net::detail
