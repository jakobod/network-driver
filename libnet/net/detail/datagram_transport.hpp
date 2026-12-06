/**
 *  @author    Jakob Otto
 *  @file      datagram_transport.hpp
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

#include "net/socket/datagram_socket.hpp"
#include "net/socket/udp_datagram_socket.hpp"

#include "net/ip/v4_endpoint.hpp"

#include "util/assert.hpp"
#include "util/config.hpp"
#include "util/logger.hpp"

#include <algorithm>
#include <list>
#include <ranges>
#include <sys/socket.h>
#include <sys/uio.h>
#include <system_error>
#include <utility>

namespace net::detail {

struct datagram {
  datagram() : datagram{util::byte_buffer{}, net::ip::v4_endpoint{}} {
    // nop
  }

  datagram(util::byte_buffer buf, ip::v4_endpoint ep)
    : buf_{std::move(buf)},
      iov_{buf_.data(), buf_.size()},
      ep_{std::move(ep)},
      addr_{to_sockaddr_in(ep_)} {
    msg_.msg_name = &addr_;
    msg_.msg_namelen = sizeof(sockaddr_in);
    msg_.msg_iov = &iov_;
    msg_.msg_iovlen = 1;
  }

  // msg_ points to other members
  datagram(const datagram&) = delete;
  datagram& operator=(const datagram&) = delete;

  void resize(std::size_t new_size) {
    buf_.resize(new_size);
    iov_ = iovec{buf_.data(), buf_.size()};
  }

  operator msghdr&() noexcept { return msg_; }

  util::byte_buffer buf_{};
  iovec iov_{};

  ip::v4_endpoint ep_{};
  sockaddr_in addr_{};

  msghdr msg_{};

  std::uint64_t id_{0};
  bool currently_submitted_{false};
};

// -- datagram_transport implementation ----------------------------------------

/// @brief Layered datagram (UDP) transport implementation.
/// Provides a transport layer for datagram-based protocols (UDP) with
/// buffer management for reading and writing. Supports layering other
/// protocol handlers on top through the NextLayer template parameter.
/// @tparam NextLayer The upper protocol layer to stack on this transport.
template <class ManagerBase, class NextLayer>
class datagram_transport
  : public layered_transport<datagram_transport<ManagerBase, NextLayer>,
                             ManagerBase,
                             NextLayer> {
  using layered_base
    = layered_transport<datagram_transport, ManagerBase, NextLayer>;

protected:
  /// Maximum payload of a UDP datagram, i.e., received data is never truncated
  static constexpr std::size_t max_datagram_size = 65'507;

public:
  using write_queue_type = std::list<datagram>;

  /// @brief Constructs a stream transport layer.
  /// @param handle The stream socket for this connection.
  /// @param mpx The multiplexer managing this socket.
  /// @param args Constructor arguments forwarded to NextLayer.
  template <class... Args>
  datagram_transport(udp_datagram_socket handle,
                     detail::multiplexer_base* mpx,
                     Args&&... args)
    : layered_base{handle, mpx, std::forward<Args>(args)...} {
    LOG_DEBUG("Creating datagram_transport with ", NET_ARG2("id", handle.id));
    read_buffer_.resize(max_datagram_size);
  }

  // -- transport_base API -----------------------------------------------------

  /// @brief Has no effect, datagrams are always received as a whole.
  void configure_next_read(receive_policy) noexcept override {
    // nop
  }

  // -- datagram_transport specific API ----------------------------------------

  void enqueue(util::byte_buffer&& datagram, ip::v4_endpoint ep) {
    // Warn about datagrams that are too big?
    num_enqueued_bytes_ += datagram.size();
    write_queue_.emplace_back(std::move(datagram), std::move(ep));
    manager_base::register_writing();
  }

  void enqueue(util::const_byte_span datagram, ip::v4_endpoint ep) {
    auto buf = transport_base::get_buffer();
    buf.assign(datagram.begin(), datagram.end());
    enqueue(std::move(buf), std::move(ep));
  }

protected:
  /// @brief Handles the result of receiving a datagram into read_buffer().
  /// A failed read closes the socket, and with it every peer.
  /// @param ep The sender of the datagram.
  /// @param read_res The size of the datagram, negative on failure.
  /// @param err The error of a failed read, {} otherwise.
  /// @return The verdict for the multiplexer.
  manager_result handle_read_result(const net::ip::v4_endpoint& ep,
                                    std::ptrdiff_t read_res,
                                    std::error_code err) {
    if (read_res < 0) {
      return is_temporary(err) ? manager_result::temporary_error
                               : manager_base::fail(err);
    }
    LOG_DEBUG("Read ",
              read_res,
              " bytes from ",
              NET_ARG2("socket", manager_base::handle().id));
    const auto consume_result = next_layer_.consume(
      *this,
      util::const_byte_span{read_buffer_.buf_.data(),
                            static_cast<std::size_t>(read_res)},
      ep);
    if (manager_base::closed() || (consume_result == manager_result::error)) {
      return manager_result::error;
    }
    return manager_result::ok;
  }

  /// @brief Handles the result of sending the datagram at `it`.
  /// A datagram that fails to send for good is dropped with a warning, as the
  /// socket stays usable for the other peers.
  /// @param write_res The number of bytes sent, negative on failure.
  /// @param err The error of a failed send, {} otherwise.
  /// @param it The sent datagram.
  /// @return The verdict for the multiplexer and the datagram after the sent
  /// one, which is removed from the queue unless the error is temporary.
  std::pair<manager_result, write_queue_type::iterator>
  handle_write_result(std::ptrdiff_t write_res,
                      std::error_code err,
                      write_queue_type::iterator it) {
    if (write_res < 0) {
      if (is_temporary(err)) {
        it->currently_submitted_ = false;
        return std::make_pair(manager_result::temporary_error,
                              write_queue_.end());
      }
      LOG_WARNING(
        "Dropping datagram to ", to_string(it->ep_), ": ", err.message());
    }
    LOG_DEBUG("Wrote ",
              write_res,
              " bytes to ",
              NET_ARG2("socket", manager_base::handle().id));
    num_enqueued_bytes_ -= it->buf_.size();
    it->buf_.clear();
    transport_base::return_buffer(std::move(it->buf_));
    it = write_queue_.erase(it);
    return std::make_pair(manager_result::ok, it);
  }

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
      } else {
        break;
      }
      ++i;
    }
    return done_writing() ? manager_result::done : manager_result::ok;
  }

  /// @brief Returns the buffer space available for reading.
  /// @return A span of the available buffer space.
  util::byte_span read_buffer() noexcept { return read_buffer_.buf_; }

  datagram& dgram() noexcept { return read_buffer_; }

  write_queue_type& write_queue() noexcept { return write_queue_; }

protected:
  using layered_base::next_layer_;

  size_t num_enqueued_bytes_{0};

  datagram read_buffer_;
  mutable write_queue_type write_queue_;
};

template <class ManagerBase, class NextLayer>
class datagram_transport_impl;

/// @brief Specialization for event_handler (epoll/kqueue).
template <class NextLayer>
class datagram_transport_impl<event_handler, NextLayer>
  : public datagram_transport<event_handler, NextLayer> {
  using base = datagram_transport<event_handler, NextLayer>;

public:
  using base::base;

  /// @brief Handles incoming connection on read event (epoll/kqueue).
  manager_result handle_read_event() override {
    LOG_TRACE();
    LOG_DEBUG("handle read_event on ",
              NET_ARG2("socket", manager_base::handle().id));
    for (size_t i = 0; i < base::max_consecutive_reads_; ++i) {
      const auto [ep, read_res] = read(
        base::template handle<udp_datagram_socket>(), base::read_buffer());
      const auto err = base::call_error(read_res);
      const auto verdict = base::handle_read_result(ep, read_res, err);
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
      auto it = base::write_queue_.begin();
      while (it != base::write_queue_.end()) {
        auto& datagram = *it;
        const auto write_res
          = write(manager_base::handle<udp_datagram_socket>(),
                  datagram.buf_,
                  datagram.ep_);
        const auto err = base::call_error(write_res);
        auto [verdict, new_it] = base::handle_write_result(write_res, err, it);
        if ((verdict == manager_result::error)
            || (verdict == manager_result::temporary_error)) {
          return verdict;
        }
        it = new_it;
      }
      base::write_queue_.erase(base::write_queue_.begin(), it);
    } while (num_consecutive_writes++ < base::max_consecutive_writes_);
    return base::done_writing() ? manager_result::done : manager_result::ok;
  }
};

template <class NextLayer>
using event_datagram_transport
  = datagram_transport_impl<event_handler, NextLayer>;

#if defined(LIB_NET_URING)

/// @brief Specialization for uring_manager (io_uring).
template <class NextLayer>
class datagram_transport_impl<uring_manager, NextLayer>
  : public datagram_transport<uring_manager, NextLayer> {
  using base = datagram_transport<uring_manager, NextLayer>;

public:
  using base::base;

  /// @brief Submits the first operation for `op`.
  /// For writing, it submits the queued datagrams, or a poll if nothing is
  /// queued, so that the application produces data only once the poll
  /// completes, and never while one of its callbacks enqueues.
  /// @param op operation::read or operation::write.
  /// @return manager_result::ok, or manager_result::error with the close
  /// reason recorded if submitting failed.
  manager_result enable(operation op) override {
    switch (op) {
      case operation::read:
        return submit_recvmsg();
      case operation::write:
        if (!base::write_queue_.empty()) {
          return submit_queued_datagrams();
        }
        return uring_manager::submitted(manager_base::mpx<uring_multiplexer>()
                                          ->submit_poll_write(*this)
                                          .first);
      default:
        ASSERT(false, "Datagram transport enabled for an unexpected operation");
        return manager_base::fail(
          std::make_error_code(std::errc::operation_not_supported));
    }
  }

  manager_result
  handle_completion(operation op, int res, std::uint64_t id) override {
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
        // the recvmsg submission only submits the sockaddr_in struct in the
        // datagram and does not directly decode the source addr - hence passing
        // the addr_ directly, instead of the ep_.
        const auto verdict
          = base::handle_read_result(base::dgram().addr_, res, err);
        if (verdict == manager_result::temporary_error) {
          return uring_manager::submitted(manager_base::mpx<uring_multiplexer>()
                                            ->submit_poll_read(*this)
                                            .first);
        }
        if (verdict != manager_result::ok) {
          return verdict;
        }
        return submit_recvmsg();
      }
      case operation::poll_read:
        return submit_recvmsg();

      case operation::write: {
        auto it = std::ranges::find_if(base::write_queue_,
                                       [id](const auto& dgram) {
                                         return dgram.id_ == id;
                                       });
        if (it == base::write_queue_.end()) {
          return manager_result::error;
        }
        const auto [verdict, _] = base::handle_write_result(res, err, it);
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
        ASSERT(false, "Datagram transport completed an unexpected operation");
        return manager_base::fail(
          std::make_error_code(std::errc::operation_not_supported));
    }
  }

private:
  manager_result submit_recvmsg() {
    return uring_manager::submitted(manager_base::mpx<uring_multiplexer>()
                                      ->submit_recvmsg(*this, base::dgram())
                                      .first);
  }

  /// Lets the application produce more data and submits what is queued
  manager_result write_more() {
    if (const auto fetched = base::fetch_more_data();
        fetched != manager_result::ok) {
      return fetched;
    }
    return submit_queued_datagrams();
  }

  manager_result submit_queued_datagrams() {
    for (auto& datagram : base::write_queue_) {
      if (!datagram.currently_submitted_) {
        const auto [success, submission_id]
          = manager_base::mpx<uring_multiplexer>()->submit_sendmsg(*this,
                                                                   datagram);
        if (!success) {
          return manager_base::fail(error::submission_failed);
        }
        datagram.id_ = submission_id;
        datagram.currently_submitted_ = true;
      }
    }
    return manager_result::ok;
  }
};

template <class NextLayer>
using uring_datagram_transport
  = datagram_transport_impl<uring_manager, NextLayer>;

#endif

} // namespace net::detail
