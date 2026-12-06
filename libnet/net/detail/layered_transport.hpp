/**
 *  @author    Jakob Otto
 *  @file      layered_transport.hpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#pragma once

#include "net/fwd.hpp"

#include "net/detail/close_notifier.hpp"
#include "net/detail/transport_base.hpp"

#include "net/manager_result.hpp"
#include "net/socket/socket.hpp"

#include "util/config.hpp"

#include <cstdint>
#include <system_error>
#include <utility>

namespace net::detail {

/// @brief The part of a transport that owns the application on top of it:
/// initializes it, passes timeouts to it and tells it about the close, see
/// net::closable_application.
/// @tparam Transport The transport deriving from this class, which is passed
/// as parent to the application.
/// @tparam ManagerBase The manager type of the multiplexer backend.
/// @tparam NextLayer The application.
template <class Transport, class ManagerBase, class NextLayer>
class layered_transport : public transport_base, public ManagerBase {
public:
  /// @brief Constructs the transport and its application.
  /// @param handle The socket of the transport.
  /// @param mpx The multiplexer managing the socket.
  /// @param xs Constructor arguments forwarded to the application.
  template <class... Ts>
  layered_transport(net::socket handle, multiplexer_base* mpx, Ts&&... xs)
    : ManagerBase{handle, mpx}, next_layer_(std::forward<Ts>(xs)...) {
    // nop
  }

  /// @brief Initializes the manager, the transport settings and the
  /// application, in this order.
  /// If initializing the application closes the transport and still
  /// succeeds, the application gets its handle_close before this returns.
  /// @param cfg The configuration object.
  /// @return The first error, success otherwise.
  [[nodiscard]] std::error_code init(const util::config& cfg) override {
    if (auto err = ManagerBase::init(cfg)) {
      return err;
    }
    if (auto err = transport_base::init(cfg)) {
      return err;
    }
    if (auto err = next_layer_.init(transport(), cfg)) {
      return err;
    }
    app_close_.initialized();
    // The handle_close of the manager ran before the application was ready
    if (manager_base::closed()) {
      app_close_.notify(next_layer_, transport(), manager_base::close_reason());
    }
    return {};
  }

  /// @copydoc manager_base::handle_timeout
  /// Returns manager_result::error if the application closed the transport.
  manager_result handle_timeout(std::uint64_t timeout_id) override {
    const auto verdict = next_layer_.handle_timeout(transport(), timeout_id);
    return manager_base::closed() ? manager_result::error : verdict;
  }

  /// @copydoc manager_base::handle_close
  /// Forwards the reason to the application if it has a handle_close, see
  /// net::closable_application.
  void handle_close(std::error_code reason) noexcept override {
    ManagerBase::handle_close(reason);
    app_close_.notify(next_layer_, transport(), reason);
  }

protected:
  /// @brief Returns the transport as passed to the application.
  /// @return The deriving transport.
  Transport& transport() noexcept { return static_cast<Transport&>(*this); }

  NextLayer next_layer_; ///< The application

private:
  close_notifier app_close_; ///< Tells the application about the close
};

} // namespace net::detail
