/**
 *  @author    Jakob Otto
 *  @file      manager_base.hpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#pragma once

#include "net/fwd.hpp"
#include "util/fwd.hpp"

#include "net/manager_result.hpp"
#include "net/operation.hpp"
#include "net/socket/socket.hpp"

#include "util/intrusive_ptr.hpp"
#include "util/ref_counted.hpp"

#include <chrono>
#include <system_error>

namespace net::detail {

/// Manages the lifetime of a socket and its events.
class manager_base : public util::ref_counted {
public:
  // -- Constructors, destructors, initialization ------------------------------

  /// @brief Constructs a manager object
  /// @param handle  The handle to manage
  /// @param mpx  The owning multiplexer
  manager_base(socket handle, multiplexer_base* mpx);

  /// @brief Initializes the manager_base
  /// @param cfg
  /// @return
  [[nodiscard]] virtual std::error_code init(const util::config& cfg);

  /// @brief Destructs a socket manager_base object
  virtual ~manager_base();

  // -- Move and assignment operations -----------------------------------------

  /// @brief Deleted copy construction
  manager_base(const manager_base&) = delete;
  /// @brief Deleted copy assignment
  manager_base& operator=(const manager_base&) = delete;
  /// @brief Deleted copy construction
  manager_base(manager_base&&) noexcept = delete;
  /// @brief Deleted move assignment
  manager_base& operator=(manager_base&&) noexcept = delete;

  // -- properties -------------------------------------------------------------

  /// @brief Returns the operation for which this manager should be initially
  /// registered
  /// @returns operation denoting the initial operation to register for
  virtual operation initial_operation() const noexcept {
    return operation::read;
  }

  /// @brief Retrieves the managed handle
  /// @tparam Socket  The type to cast the handle to, net::socket by default
  /// @returns the managed handle
  template <std::derived_from<socket> Socket = socket>
  Socket handle() const noexcept {
    return socket_cast<Socket>(handle_);
  }

  /// @brief Returns the owning multiplexer
  /// @tparam Multiplexer  The type to cast the multiplexer to,
  ///.                     detail::multiplexer_base by default
  /// @return a reference to the owning multiplexer
  template <std::derived_from<multiplexer_base> Multiplexer
            = detail::multiplexer_base>
  Multiplexer* mpx() const noexcept {
    return static_cast<Multiplexer*>(mpx_);
  }

  /// @brief Returns registered operation mask.
  /// @returns operation mask denoting the currently registered operations
  operation mask() const noexcept { return mask_; }

  /// @brief Sets the event mask to the given flag(s).
  /// @param flag The operation flag(s) to set as the mask
  void mask_set(operation flag) noexcept { mask_ = flag; }

  /// @brief Adds given flag(s) to the event mask.
  /// @param flag The operation flag(s) to add
  /// @return true if the mask was modified, false otherwise
  bool mask_add(operation flag) noexcept;

  /// @brief Tries to clear given flag(s) from the event mask.
  /// @param flag The operation flag(s) to remove
  /// @return true if the mask was modified, false otherwise
  bool mask_del(operation flag) noexcept;

  bool mask_contains(operation flag) const noexcept;

  // -- Event handling ---------------------------------------------------------

  /// @brief Registers this manager for read events on its socket.
  /// Does nothing if the manager is closed. If the multiplexer rejects the
  /// registration right away, the manager is closed with the error as its
  /// reason before this returns.
  void register_reading();

  /// @brief Registers this manager for write events on its socket.
  /// Does nothing if the manager is closed. If the multiplexer rejects the
  /// registration right away, the manager is closed with the error as its
  /// reason before this returns.
  void register_writing();

  // -- Timeout handling -------------------------------------------------------

  /// @brief Sets a timeout to trigger after the specified duration.
  /// @param in The duration to wait before the timeout fires
  /// @return A unique timeout identifier that can be used to cancel or identify
  /// the timeout. The timeout of a closed manager never fires.
  uint64_t set_timeout_in(std::chrono::steady_clock::duration in);

  /// @brief Sets a timeout to trigger at the specified absolute time point.
  /// @param when The absolute time point at which the timeout should fire
  /// @return A unique timeout identifier that can be used to cancel or identify
  ///         the timeout. The timeout of a closed manager never fires.
  uint64_t set_timeout_at(std::chrono::steady_clock::time_point when);

  /// @brief Handles a timeout event for this manager.
  /// @param timeout_id The identifier of the timeout that fired
  /// @return The result of handling the timeout event
  virtual manager_result handle_timeout(uint64_t timeout_id);

  // -- Closing ----------------------------------------------------------------

  /// @brief Records why this manager fails, for returning it as the verdict.
  /// Usage: `return fail(code);`. The reason is merged into the close reason
  /// like with record_close_reason().
  /// @param reason The reason of the failure. Must not be {}.
  /// @return manager_result::error, which closes the manager.
  [[nodiscard]] manager_result fail(std::error_code reason) noexcept;

  /// @brief Returns the reason recorded so far for closing this manager.
  /// @return The recorded reason, {} if none was recorded yet.
  [[nodiscard]] std::error_code close_reason() const noexcept {
    return close_reason_;
  }

  /// @brief Returns whether this manager was closed.
  /// A closed manager is inert: mask() is operation::none, registering for
  /// events does nothing, its timeouts never fire and the multiplexer ignores
  /// its verdicts.
  /// @return True after the multiplexer removed this manager.
  [[nodiscard]] bool closed() const noexcept { return closed_; }

  /// @brief Handles the removal of this manager from its multiplexer.
  /// Called exactly once for every manager that was registered with a
  /// multiplexer, including one whose init() failed, on the multiplexer thread.
  /// Not called for managers that are still registered when the multiplexer is
  /// destroyed. When it is called, the manager was removed from the
  /// multiplexer, its timeouts were erased and closed() is true.
  ///
  /// It may run while one of this manager's own handlers is on the stack, e.g.,
  /// when the handler calls `mpx()->shutdown()` or when registering for writing
  /// fails. Adding managers to the multiplexer and shutting it down are allowed
  /// from here.
  ///
  /// The default implementation only logs the reason.
  /// @param reason Why the manager was closed, never {}. Compare it with
  /// net::severity to tell an expected end (info) from a problem.
  virtual void handle_close(std::error_code reason) noexcept;

protected:
  /// @brief Records a reason for closing this manager without closing it.
  /// The reason with the higher net::severity wins; for equal severity the
  /// first recorded reason stays. Does nothing once the manager is closed, so
  /// close_reason() stays the reason passed to handle_close().
  /// @param reason The reason to record. Must not be {}.
  void record_close_reason(std::error_code reason) noexcept;

  // -- Error handling ---------------------------------------------------------

  /// @brief Reports a failure of the whole multiplexer, which shuts it down.
  /// Not meant for failures of a single connection: those close only the
  /// connection, via the `error` verdict or fail().
  /// @param err The error that broke the multiplexer.
  virtual void handle_error(std::error_code err) const;

private:
  friend class multiplexer_base;

  /// The managed socket handle
  socket handle_{invalid_socket};
  /// Reference to the multiplexer owning this manager_base
  multiplexer_base* mpx_{nullptr};
  /// The mask containing all currently registered events
  operation mask_{operation::none};
  /// Why this manager is closed, {} until a reason is recorded
  std::error_code close_reason_;
  /// Whether the multiplexer removed this manager
  bool closed_{false};
};

/// @brief Alias for util::intrusive_ptr<manager_base>
using manager_base_ptr = util::intrusive_ptr<manager_base>;

} // namespace net::detail
