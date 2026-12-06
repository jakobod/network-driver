/**
 *  @author    Jakob Otto
 *  @file      datagram_transport.hpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#pragma once

#include "net/fwd.hpp"

#include "net/detail/datagram_endpoint_wrapper.hpp"

#include "net/manager_result.hpp"

#include "util/logger.hpp"

#include <algorithm>
#include <functional>
#include <ranges>
#include <system_error>
#include <unordered_map>

namespace net::detail {

/// @brief Runs one application per peer on a shared datagram socket.
/// A failing application closes only its peer: it gets its close reason via
/// its optional handle_close, and the next datagram from the same endpoint
/// starts a new application. When the socket closes, every application gets
/// the reason of the socket.
template <class NextLayer>
class datagram_dispatcher {
  template <class Parent>
  struct parent_wrapper {
    Parent& parent_;
    datagram_dispatcher& self;

    void enqueue(util::byte_buffer&& buf, net::ip::v4_endpoint ep) {
      // dispatcher logic here, e.g., routing, framing
      parent_.enqueue(std::move(buf), ep);
    }

    void enqueue(util::const_byte_span buf, net::ip::v4_endpoint ep) {
      // dispatcher logic here, e.g., routing, framing
      parent_.enqueue(buf, ep);
    }

    void configure_next_read(receive_policy pol, net::ip::v4_endpoint) {
      parent_.configure_next_read(pol);
    }

    /// @brief Sets a timeout to trigger after the specified duration.
    /// @param in The duration to wait before the timeout fires
    /// @return A unique timeout identifier that can be used to cancel or
    /// identify the timeout
    uint64_t set_timeout_in(std::chrono::steady_clock::duration in,
                            net::ip::v4_endpoint ep) {
      const auto id = parent_.set_timeout_in(in);
      self.timeouts_.emplace(id, ep);
      return id;
    }

    /// @brief Sets a timeout to trigger at the specified absolute time point.
    /// @param when The absolute time point at which the timeout should fire
    /// @return A unique timeout identifier that can be used to cancel or
    /// identify
    ///         the timeout
    uint64_t set_timeout_at(std::chrono::steady_clock::time_point when,
                            net::ip::v4_endpoint ep) {
      const auto id = parent_.set_timeout_at(when);
      self.timeouts_.emplace(id, ep);
      return id;
    }

    // get_buffer()?
  };
  // explicit deduction guide
  template <class Parent>
  parent_wrapper(Parent&, datagram_dispatcher&) -> parent_wrapper<Parent>;

public:
  using application_factory_type = std::function<NextLayer()>;

  datagram_dispatcher(application_factory_type factory)
    : factory_{std::move(factory)} {
    // nop
  }

  [[nodiscard]] std::error_code init(auto&, const util::config& cfg) {
    cfg_ = std::addressof(cfg);
    return {};
  }

  /// @brief Lets the application of every peer produce data. A failing
  /// application only removes its peer.
  /// @param parent The transport.
  /// @return manager_result::ok.
  manager_result produce(auto& parent) {
    parent_wrapper wrapper{parent, *this};
    for (auto it = layers_.begin(); !closed() && (it != layers_.end());) {
      const auto current = it++;
      const auto verdict = current->second.produce(wrapper);
      if (closed()) {
        break;
      }
      if (verdict == manager_result::error) {
        current->second.apply_error_default();
        remove_peer(wrapper, current->first);
      }
    }
    return manager_result::ok;
  }

  bool has_more_data() const noexcept {
    return std::any_of(layers_.begin(), layers_.end(), [](const auto& p) {
      return p.second.has_more_data();
    });
  }

  /// @brief Passes the datagram to the application of the sending peer.
  /// A failing application only removes its peer, never the shared socket.
  /// @param parent The transport.
  /// @param data The received datagram.
  /// @param ep The sender of the datagram.
  /// @return manager_result::ok.
  manager_result
  consume(auto& parent, util::const_byte_span data, net::ip::v4_endpoint ep) {
    if (closed()) {
      return manager_result::ok;
    }
    parent_wrapper wrapper{parent, *this};
    auto* layer = next_layer(wrapper, ep);
    if (layer == nullptr) {
      return manager_result::ok;
    }
    const auto verdict = layer->consume(wrapper, data, ep);
    if (!closed() && (verdict == manager_result::error)) {
      layer->apply_error_default();
      remove_peer(wrapper, ep);
    }
    return manager_result::ok;
  }

  /// @brief Passes a timeout to the application of the peer that set it. A
  /// failing application only removes its peer.
  /// @param parent The transport.
  /// @param id The id of the timeout.
  /// @return manager_result::ok.
  manager_result handle_timeout(auto& parent, uint64_t id) {
    if (closed()) {
      return manager_result::ok;
    }
    const auto timeout = timeouts_.find(id);
    if (timeout == timeouts_.end()) {
      return manager_result::ok; // The peer has been removed in the meantime
    }
    const auto ep = timeout->second;
    timeouts_.erase(timeout);
    const auto layer = layers_.find(ep);
    if (layer == layers_.end()) {
      return manager_result::ok;
    }

    parent_wrapper wrapper{parent, *this};
    const auto verdict = layer->second.handle_timeout(wrapper, id);
    if (!closed() && (verdict == manager_result::error)) {
      layer->second.apply_error_default();
      remove_peer(wrapper, ep);
    }
    return manager_result::ok;
  }

  /// @brief Passes the close of the socket to the application of every peer.
  /// The peers are not freed, as this can run while one of their callbacks
  /// is on the stack. Afterwards, the dispatcher ignores every call.
  /// @param parent The transport.
  /// @param reason Why the socket closed. Must not be {}.
  void handle_close(auto& parent, std::error_code reason) noexcept {
    if (closed()) {
      return;
    }
    close_reason_ = reason;
    parent_wrapper wrapper{parent, *this};
    for (auto& entry : layers_) {
      close_peer(wrapper, entry.second);
    }
  }

private:
  using peer_type = datagram_endpoint_wrapper<NextLayer>;

  /// Whether the socket closed, i.e., handle_close was called
  bool closed() const noexcept { return static_cast<bool>(close_reason_); }

  /// Returns the peer of the endpoint, creates it if there is none yet. Returns
  /// nullptr if its init fails, or if the socket closed during the init.
  peer_type* next_layer(auto& wrapper, net::ip::v4_endpoint ep) {
    if (const auto it = layers_.find(ep); it != layers_.end()) {
      return &it->second;
    }
    auto& layer = layers_.try_emplace(ep, ep, factory_()).first->second;
    if (auto err = layer.init(wrapper, *cfg_)) {
      LOG_ERROR("Failed to initialize new endpoint ",
                NET_ARG2("err", err.message()));
      // Removes the timeouts set during the init, but tells the application
      // nothing, as its init failed
      layer.record_close_reason(err);
      remove_peer(wrapper, ep);
      return nullptr;
    }
    if (closed()) {
      // The application missed the close of all peers during its init
      close_peer(wrapper, layer);
      return nullptr;
    }
    return &layer;
  }

  /// Passes the close of the socket to the application of a peer
  void close_peer(auto& wrapper, peer_type& peer) {
    peer.record_close_reason(close_reason_);
    peer.handle_close(wrapper, peer.close_reason());
  }

  /// Removes a peer and passes its close reason to its application. Takes a
  /// copy of the endpoint, as it may be the key of the removed entry.
  void remove_peer(auto& wrapper, const net::ip::v4_endpoint ep) {
    auto node = layers_.extract(ep);
    if (node.empty()) {
      return;
    }
    std::erase_if(timeouts_, [ep](const auto& p) { return p.second == ep; });
    // A closed peer sets no timeouts, so none can reach the next peer of the
    // endpoint
    auto& peer = node.mapped();
    peer.handle_close(wrapper, peer.close_reason());
  }

  std::unordered_map<net::ip::v4_endpoint, peer_type> layers_;
  std::unordered_map<std::uint64_t, net::ip::v4_endpoint> timeouts_;
  const util::config* cfg_{nullptr};
  application_factory_type factory_;
  std::error_code close_reason_; ///< Why the socket closed, {} while open
};

} // namespace net::detail
