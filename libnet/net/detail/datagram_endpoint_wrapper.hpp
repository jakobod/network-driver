/**
 *  @author    Jakob Otto
 *  @file      datagram_transport.hpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#pragma once

#include "net/fwd.hpp"

#include "net/detail/close_notifier.hpp"
#include "net/detail/close_reason.hpp"
#include "net/detail/datagram_transport.hpp"
#include "net/detail/transport_base.hpp"

#include "net/manager_result.hpp"

#include <cstdint>
#include <limits>
#include <ranges>
#include <system_error>

namespace net::detail {

/// @brief Connects the application of one peer to a datagram_dispatcher.
/// Each peer has its own close reason, which the dispatcher passes to the
/// application's optional handle_close when it removes the peer. Once the
/// peer is closed, what its application enqueues is dropped and its timeouts
/// are not set.
template <class NextLayer>
class datagram_endpoint_wrapper {
public:
  /// The timeout id that set_timeout_in() and set_timeout_at() return for a
  /// closed peer. It never fires.
  static constexpr std::uint64_t inert_timeout_id
    = std::numeric_limits<std::uint64_t>::max();

private:
  template <class Parent>
  struct parent_wrapper {
    Parent& parent_;
    datagram_endpoint_wrapper& self;

    /// @brief Records why this peer fails, for returning it as the verdict.
    /// Usage: `return parent.fail(code);`. Closes only this peer.
    /// @param reason The reason of the failure. Must not be {}.
    /// @return manager_result::error, which removes the peer.
    [[nodiscard]] manager_result fail(std::error_code reason) noexcept {
      self.record_close_reason(reason);
      return manager_result::error;
    }

    void enqueue(util::byte_buffer&& buf) {
      if (!self.closed_) {
        parent_.enqueue(std::move(buf), self.ep_);
      }
    }

    void enqueue(util::const_byte_span buf) {
      if (!self.closed_) {
        parent_.enqueue(buf, self.ep_);
      }
    }

    void configure_next_read(receive_policy pol) {
      if (!self.closed_) {
        parent_.configure_next_read(pol, self.ep_);
      }
    }

    uint64_t set_timeout_in(std::chrono::steady_clock::duration in) {
      return self.closed_ ? inert_timeout_id
                          : parent_.set_timeout_in(in, self.ep_);
    }

    uint64_t set_timeout_at(std::chrono::steady_clock::time_point when) {
      return self.closed_ ? inert_timeout_id
                          : parent_.set_timeout_at(when, self.ep_);
    }
  };
  // explicit deduction guide
  template <class Parent>
  parent_wrapper(Parent&, datagram_endpoint_wrapper&) -> parent_wrapper<Parent>;

public:
  datagram_endpoint_wrapper(net::ip::v4_endpoint ep, NextLayer&& next_layer)
    : ep_{std::move(ep)}, next_layer_{std::move(next_layer)} {
    // nop
  }

  [[nodiscard]] std::error_code init(auto& parent, const util::config& cfg) {
    parent_wrapper wrapper{parent, *this};
    if (auto err = next_layer_.init(wrapper, cfg)) {
      return err;
    }
    app_close_.initialized();
    return {};
  }

  manager_result produce(auto& parent) {
    parent_wrapper wrapper{parent, *this};
    return next_layer_.produce(wrapper);
  }

  bool has_more_data() const noexcept { return next_layer_.has_more_data(); }

  manager_result
  consume(auto& parent, util::const_byte_span data, net::ip::v4_endpoint ep) {
    if (ep_ != ep) {
      return manager_result::error;
    }
    parent_wrapper wrapper{parent, *this};
    return next_layer_.consume(wrapper, data);
  }

  manager_result handle_timeout(auto& parent, uint64_t id) {
    parent_wrapper wrapper{parent, *this};
    return next_layer_.handle_timeout(wrapper, id);
  }

  // -- Closing ----------------------------------------------------------------

  /// @brief Records a reason for closing this peer, see merge_close_reason().
  /// @param reason The reason to record. Must not be {}.
  void record_close_reason(std::error_code reason) noexcept {
    merge_close_reason(close_reason_, reason);
  }

  /// @brief Applies the default reason of an `error` verdict, see
  /// merge_error_default().
  void apply_error_default() noexcept { merge_error_default(close_reason_); }

  /// @brief Returns the reason recorded so far for closing this peer.
  /// @return The recorded reason, {} if none was recorded yet.
  [[nodiscard]] std::error_code close_reason() const noexcept {
    return close_reason_;
  }

  /// @brief Closes this peer and passes the close to the application, if it
  /// has a handle_close and its init succeeded. Does nothing when called
  /// again.
  /// @param parent The layer below, as passed to the other callbacks.
  /// @param reason Why the peer was closed. Must not be {}.
  void handle_close(auto& parent, std::error_code reason) noexcept {
    closed_ = true;
    parent_wrapper wrapper{parent, *this};
    app_close_.notify(next_layer_, wrapper, reason);
  }

private:
  net::ip::v4_endpoint ep_;
  NextLayer next_layer_;
  std::error_code close_reason_; ///< Why the peer closes, {} if not known yet
  close_notifier app_close_;     ///< Tells the application about the close
  bool closed_{false};           ///< Whether handle_close was called
};

} // namespace net::detail
