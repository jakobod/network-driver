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
#include "net/detail/multiplexer_base.hpp"
#include "net/detail/transport_base.hpp"
#if defined(LIB_NET_URING)
#  include "net/detail/uring_manager.hpp"
#  include "net/detail/uring_multiplexer.hpp"
#endif

#include "net/manager_result.hpp"
#include "net/receive_policy.hpp"
#include "net/socket/stream_socket.hpp"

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
class stream_transport_base : public transport_base, public ManagerBase {
public:
  /// @brief Constructs a stream transport layer.
  /// @param handle The stream socket for this connection.
  /// @param mpx The multiplexer managing this socket.
  /// @param xs Constructor arguments forwarded to NextLayer.
  template <class... Ts>
  stream_transport_base(stream_socket handle,
                        detail::multiplexer_base* mpx,
                        Ts&&... xs)
    : ManagerBase{handle, mpx}, next_layer_(std::forward<Ts>(xs)...) {
    LOG_DEBUG("Creating stream_transport with ", NET_ARG2("id", handle.id));
  }

  /// @brief Initializes the transport with configuration.
  /// Sets the socket to non-blocking mode and initializes the next layer.
  /// @param cfg The configuration object.
  /// @return An error if initialization fails, success otherwise.
  [[nodiscard]] std::error_code init(const util::config& cfg) override {
    LOG_DEBUG("init stream_transport with ",
              NET_ARG2("socket", manager_base::handle().id));
    if (auto err = ManagerBase::init(cfg)) {
      return err;
    }
    if (auto err = transport_base::init(cfg)) {
      return err;
    }
    return next_layer_.init(*this, cfg);
  }

  // -- manager_base API -------------------------------------------------------

  manager_result handle_timeout(uint64_t id) override {
    return next_layer_.handle_timeout(*this, id);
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
  manager_result handle_read_result(int read_res) {
    if (read_res < 0) {
      // Check whether the error is temporary, i.e., EAGAIN
      return last_socket_error_is_temporary() ? manager_result::temporary_error
                                              : manager_result::error;
    } else if (read_res == 0) {
      return manager_result::done; // Disconnect
    } else {
      LOG_DEBUG("Read ",
                read_res,
                " bytes from ",
                NET_ARG2("socket", manager_base::handle().id));
      received_ += read_res;
      if (received_ >= min_read_size_) {
        const auto consume_result = next_layer_.consume(
          *this, util::const_byte_span{read_buffer_.data(), received_});
        if (consume_result == manager_result::error) {
          return manager_result::error;
        }
        received_ = 0;
      }
      return manager_result::ok;
    }
  }

  manager_result handle_write_result(int write_res) {
    if (write_res < 0) {
      if (last_socket_error_is_temporary()) {
        return manager_result::temporary_error;
      } else {
        return manager_result::error;
      }
    }
    LOG_DEBUG("Wrote ",
              write_res,
              " bytes to ",
              NET_ARG2("socket", manager_base::handle().id));
    remove_written_data_from_queue(write_res);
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

  manager_result fetch_more_data() {
    size_t i = 0;
    while ((num_enqueued_bytes_ < transport_base::max_enqueued_bytes_)
           && (i < transport_base::max_consecutive_fetches_)) {
      if (next_layer_.has_more_data()) {
        next_layer_.produce(*this);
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
  mutable NextLayer next_layer_; // The next protocol layer in the stack.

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
      const auto verdict = base::handle_read_result(read_res);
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
      if (base::fetch_more_data() == manager_result::done) {
        return manager_result::done;
      }
      const auto write_res = writev(manager_base::handle<stream_socket>(),
                                    base::iovecs());
      const auto verdict = base::handle_write_result(write_res);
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

  manager_result enable(operation op) override {
    switch (op) {
      case operation::read: {
        auto [success, submission_id]
          = manager_base::mpx<uring_multiplexer>()->submit_read(
            *this, base::read_buffer());
        return success ? manager_result::ok : manager_result::error;
      }
      case operation::write: {
        base::fetch_more_data();
        if (base::done_writing()) {
          return manager_result::done;
        }
        return submit_write();
      }

      default:
        LOG_ERROR("pollset_updater enabled for operation other than "
                  "operation::read/operation::write");
        return manager_result::error;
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
    switch (op) {
      case operation::read: {
        const auto verdict = base::handle_read_result(res);
        if (verdict == manager_result::temporary_error) {
          manager_base::mpx<uring_multiplexer>()->submit_poll_read(*this);
          return verdict;
        } else if (verdict != manager_result::ok) {
          return verdict;
        }
      }
        [[fallthrough]];
      case operation::poll_read:
        manager_base::mpx<uring_multiplexer>()->submit_read(
          *this, base::read_buffer());
        return manager_result::ok;

      case operation::write: {
        const auto verdict = base::handle_write_result(res);
        if (verdict == manager_result::temporary_error) {
          manager_base::mpx<uring_multiplexer>()->submit_poll_write(*this);
          return verdict;
        } else if (verdict != manager_result::ok) {
          return verdict;
        }
      }
        [[fallthrough]];
      case operation::poll_write:
        base::fetch_more_data();
        if (base::done_writing()) {
          return manager_result::done;
        }
        return submit_write();

      default:
        LOG_ERROR(NET_ARG(op), " not handled by uring_stream_transport");
        return manager_result::error;
    }
  }

private:
  manager_result submit_write() {
    // Enqueueing more data may reallocate the iovecs before they are submitted
    const auto iovecs = base::iovecs();
    submitted_iovecs_.assign(iovecs.begin(), iovecs.end());
    const auto [success, submission_id]
      = manager_base::mpx<uring_multiplexer>()->submit_writev(
        *this, submitted_iovecs_);
    return success ? manager_result::ok : manager_result::error;
  }

  std::vector<iovec> submitted_iovecs_;
};

template <class NextLayer>
using uring_stream_transport = stream_transport<uring_manager, NextLayer>;

#endif

} // namespace net::detail
