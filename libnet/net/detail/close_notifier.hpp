/**
 *  @author    Jakob Otto
 *  @file      close_notifier.hpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#pragma once

#include "net/application.hpp"

#include <system_error>
#include <type_traits>
#include <utility>

namespace net::detail {

/// @brief Calls the optional handle_close() of an application at most once,
/// and only after its init() succeeded, as net::closable_application promises.
/// Used by the layers that own an application.
class close_notifier {
public:
  /// @brief Records that the init() of the application succeeded.
  void initialized() noexcept { initialized_ = true; }

  /// @brief Calls `app.handle_close(parent, reason)` if the application has
  /// that member and was initialized, unless it was notified before.
  /// @param app The application.
  /// @param parent The layer passed as parent to the application's callbacks.
  /// @param reason Why the application's connection closed. Must not be {}.
  template <class App, class Parent>
  void notify(App& app, Parent& parent, std::error_code reason) noexcept {
    if (!std::exchange(initialized_, false)) {
      return;
    }
    if constexpr (closable_application<App, Parent>) {
      static_assert(std::is_void_v<decltype(app.handle_close(parent, reason))>,
                    "handle_close of an application must return void");
      app.handle_close(parent, reason);
    }
  }

private:
  bool initialized_{false}; ///< Initialized and not notified yet
};

} // namespace net::detail
