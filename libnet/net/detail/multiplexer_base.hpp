/**
 *  @author    Jakob Otto
 *  @file      multiplexer_base.hpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#pragma once

#include "net/fwd.hpp"
#include "util/fwd.hpp"

#include "net/detail/acceptor.hpp"
#include "net/detail/manager_base.hpp"
#include "net/detail/pollset_updater.hpp"
#include "net/detail/uring_manager.hpp"

#include "net/error.hpp"
#include "net/operation.hpp"
#include "net/socket/pipe_socket.hpp"
#include "net/socket/socket_id.hpp"
#include "net/timeout_entry.hpp"

#include "net/socket/tcp_accept_socket.hpp"

#include "net/ip/v4_address.hpp"
#include "net/ip/v4_endpoint.hpp"

#include "util/binary_serializer.hpp"
#include "util/byte_buffer.hpp"
#include "util/config.hpp"

#include <atomic>
#include <chrono>
#include <functional>
#include <limits>
#include <memory>
#include <set>
#include <system_error>
#include <thread>
#include <unordered_map>

namespace net::detail {

/// @brief Abstract base class for event-driven multiplexers.
/// Defines the interface and common functionality for socket management and
/// event handling. Concrete implementations (epoll, kqueue, uring) override
/// the event-specific methods. Manages socket managers, timeouts, and provides
/// thread-safe operation queueing via pipes.
class multiplexer_base {
  friend class manager_base;

protected:
  /// @brief Container type for socket managers.
  using manager_map = std::unordered_map<socket_id, manager_base_ptr>;

  // Timeout handling types
  /// @brief Optional time point for timeout tracking.
  using optional_timepoint
    = std::optional<std::chrono::steady_clock::time_point>;
  /// @brief Set of scheduled timeouts.
  using timeout_entry_set = std::set<timeout_entry>;

public:
  // -- constructors, destructors, initialization ------------------------------

  /// @brief Default constructs a multiplexer base.
  multiplexer_base() = default;

  /// @brief Virtual destructor.
  virtual ~multiplexer_base() = default;

  /// @brief Copy construction is deleted.
  multiplexer_base(const multiplexer_base& other) = delete;

  /// @brief Move construction is deleted (managers point to their multiplexer).
  multiplexer_base(multiplexer_base&& other) noexcept = delete;

  /// @brief Copy assignment is deleted.
  multiplexer_base& operator=(const multiplexer_base& other) = delete;

  /// @brief Move assignment is deleted.
  multiplexer_base& operator=(multiplexer_base&& other) noexcept = delete;

  /// @brief Initializes the multiplexer with factory and configuration.
  /// Creates the acceptance socket listening on the configured address and
  /// port, sets up the pollset updater pipe for thread-safe operations, and
  /// prepares the event handling infrastructure.
  /// @tparam ManagerBase The concrete manager type to use.
  /// @param factory Factory function for creating managers for accepted
  /// connections.
  /// @param cfg Configuration parameters (address, port, etc.).
  /// @return Error on failure, success otherwise. Besides socket errors:
  /// error::already_initialized, error::invalid_port if multiplexer.port is
  /// not in 0..65535, or the util::error of a config entry with a wrong type.
  template <class ManagerBase>
  [[nodiscard]] std::error_code
  init(acceptor_factory factory, const util::config& cfg) {
    LOG_TRACE();
    if (initialized_) {
      return error::already_initialized;
    }
    // Read the configuration first, so that a bad entry leaves no state behind
    const auto enable_tcp = cfg.get_or("multiplexer.enable_tcp", true);
    if (!enable_tcp) {
      return enable_tcp.error();
    }
    const auto local = cfg.get_or("multiplexer.local", true);
    if (!local) {
      return local.error();
    }
    const auto port = cfg.get_or<std::int64_t>("multiplexer.port", 0);
    if (!port) {
      return port.error();
    }
    if ((*port < 0) || (*port > std::numeric_limits<uint16_t>::max())) {
      return error::invalid_port;
    }
    cfg_ = cfg;
    // Create pollset updater
    auto pipe_res = make_pipe();
    if (!pipe_res) {
      return pipe_res.error();
    }
    auto pipe_fds = *pipe_res;
    pipe_reader_ = pipe_fds.first;
    pipe_writer_ = pipe_fds.second;
    {
      auto updater = util::make_intrusive<pollset_updater<ManagerBase>>(
        pipe_reader_, this);
      const auto initial = updater->initial_operation();
      add(std::move(updater), initial);
    }

    if (*enable_tcp) { // Create Acceptor
      auto res = net::make_tcp_accept_socket(ip::v4_endpoint(
        (*local ? ip::v4_address::localhost : ip::v4_address::any),
        static_cast<uint16_t>(*port)));
      if (!res) {
        return res.error();
      }
      auto accept_socket_pair = *res;
      auto accept_socket = accept_socket_pair.first;
      set_tcp_port(accept_socket_pair.second);

      {
        auto acc = util::make_intrusive<acceptor<ManagerBase>>(
          accept_socket, this, std::move(factory));
        const auto initial = acc->initial_operation();
        add(std::move(acc), initial);
      }
    }
    initialized_ = true;
    return {};
  }

  // -- Thread functions -------------------------------------------------------

  /// @brief Creates and starts a thread running the multiplexer event loop
  /// indefinitely.
  void start();

private:
  /// @brief Main event loop function (runs in multiplexer thread).
  void run();

public:
  /// @brief Initiates graceful shutdown of the multiplexer.
  /// Signals the event loop to exit and stops accepting new connections. On the
  /// multiplexer thread, every manager without pending writes is closed right
  /// away with std::errc::operation_canceled, the others after their writes;
  /// managers added afterwards are dropped without being registered.
  virtual void shutdown();

  /// @brief Blocks until the multiplexer thread completes.
  void join();

  /// @brief Returns whether the multiplexer is currently running.
  /// @return True if the event loop is active.
  bool is_running() const noexcept;

  /// @brief Sets the ID of the multiplexer thread (for debugging).
  /// @param tid The thread ID; defaults to empty/unset.
  void set_thread_id(std::thread::id tid = {}) noexcept;

  // -- members ----------------------------------------------------------------

  /// @brief Returns the current number of active socket managers.
  /// @return The count of managed sockets.
  std::size_t num_socket_managers() const noexcept { return num_managers_; }

  /// @brief Returns the TCP port the multiplexer is listening on.
  /// @return The listening port number, 0 if TCP is disabled.
  uint16_t port() const noexcept { return tcp_port_; }

  /// @brief Returns a reference to the configuration used to initialize this
  /// multiplexer.
  /// @return Const reference to the config.
  const util::config& cfg() const noexcept { return cfg_; }

  /// @brief Returns whether the multiplexer is shutting down.
  /// @return True if shutdown has been initiated.
  bool shutting_down() const noexcept { return shutting_down_; }

protected:
  /// @brief Checks whether a manager added on the multiplexer thread has to be
  /// dropped because the multiplexer is shutting down.
  /// Otherwise, a manager added from a handle_close during the shutdown would
  /// keep the event loop alive. A dropped manager gets no handle_close(), as it
  /// was never registered.
  /// @param mgr The manager that is about to be added.
  /// @return True if the caller must drop the manager.
  [[nodiscard]] bool drop_if_shutting_down(const manager_base& mgr) const;

  /// @brief Inserts a manager into the internal registry and initializes it.
  /// If init() fails, the manager is closed with that error. Initializing may
  /// also close the manager otherwise, e.g., when it shuts the multiplexer
  /// down. Backends register the handle for events before calling this, if
  /// their initialization needs that, and enable the initial operation only
  /// if this returns true.
  /// @param mgr The manager to add. The caller's reference keeps the manager
  /// alive if initializing removes it again.
  /// @return True if the manager is still registered after initializing it.
  [[nodiscard]] bool insert_and_init(const manager_base_ptr& mgr);

  /// @brief Removes a manager and its timeouts by socket handle, and closes it.
  /// This is the only way managers are removed. In this order, it erases the
  /// manager and its timeouts, stops the event loop if this was the last
  /// manager during a shutdown, records net::error::closed_by_application if
  /// no reason was recorded, marks the manager closed and calls its
  /// handle_close(). Does nothing if no manager has the handle.
  ///
  /// Backends override this to unregister the handle first, and then call this
  /// implementation. The manager may be destroyed when this returns, unless
  /// the caller holds a reference.
  /// @param handle The socket to remove.
  virtual void del(net::socket handle);

  /// @brief Applies the verdict of a manager's handler.
  /// Ignores verdicts of closed managers. `done` disables the operation and
  /// removes the manager if nothing else is registered; `error` applies
  /// merge_error_default() to the close reason and removes the manager.
  /// @param mgr The manager whose handler returned the verdict. The caller
  /// holds a reference, as the manager may be removed.
  /// @param res The verdict.
  /// @param op The registered operation the handler ran for.
  void handle_result(manager_base& mgr, manager_result res, operation op);

  /// @brief Records a close reason on a manager, see
  /// manager_base::record_close_reason().
  /// @param mgr The manager to record the reason on.
  /// @param reason The reason to record. Must not be {}.
  static void record_close_reason(manager_base& mgr,
                                  std::error_code reason) noexcept {
    mgr.record_close_reason(reason);
  }

  /// @brief Retrieves a manager by socket handle with type casting.
  /// @tparam Manager The typed manager class.
  /// @param handle The socket identifier.
  /// @return Pointer to the manager, or nullptr if not found.
  template <class Manager = manager_base>
  const Manager* manager(net::socket handle) const noexcept {
    auto it = managers_.find(handle.id);
    if (it != managers_.end()) {
      return static_cast<Manager*>(it->second.get());
    }
    return nullptr;
  }

  /// @brief Mutable version of manager retrieval.
  /// @tparam Manager The typed manager class.
  /// @param handle The socket identifier.
  /// @return Mutable pointer to the manager, or nullptr if not found.
  template <class Manager = manager_base>
  Manager* manager(net::socket handle) noexcept {
    return const_cast<Manager*>(std::as_const(*this).manager<Manager>(handle));
  }

  /// @brief Checks if any managers are currently registered.
  /// @return True if managers exist.
  bool has_managers() const noexcept { return !managers_.empty(); }

public:
  // -- Event handling interface -----------------------------------------------

  /// @brief Registers a socket manager and enables initial operations.
  /// Concrete subclasses implement backend-specific registration logic.
  /// @param mgr The manager to register.
  /// @param initial The operations to monitor immediately (read/write/accept).
  virtual void add(manager_base_ptr mgr, operation initial) = 0;

private:
  /// @brief Enables monitoring of a specific operation for a manager.
  /// Subclasses implement backend-specific operation enabling.
  /// @param mgr The manager to modify.
  /// @param op The operation to enable (read/write).
  virtual void enable(manager_base& mgr, operation op) = 0;

  /// @brief Disables monitoring of a specific operation for a manager.
  /// Optionally removes the manager if no operations remain.
  /// @param mgr The manager to modify.
  /// @param op The operation to disable.
  /// @param remove If true, delete the manager when no operations remain.
  virtual void disable(manager_base& mgr, operation op, bool remove) = 0;

public:
  /// @brief Performs a single event polling iteration.
  /// Subclasses implement backend-specific event retrieval and dispatch.
  /// @param blocking If true, wait for events; if false, return immediately.
  /// @return Error on failure, success otherwise.
  [[nodiscard]] virtual std::error_code poll_once(bool blocking) = 0;

private:
  // -- Timeout management -----------------------------------------------------

  /// @brief Schedules a timeout callback for a manager at a specific time
  /// point.
  /// @param mgr The manager that requested the timeout.
  /// @param when The time point at which the timeout should fire.
  /// @return A timeout ID for later cancellation.
  std::uint64_t set_timeout(manager_base& mgr,
                            std::chrono::steady_clock::time_point when);

  /// @brief Takes the next timeout ID without scheduling a timeout.
  /// @return A timeout ID that was never returned before.
  std::uint64_t next_timeout_id() noexcept { return current_timeout_id_++; }

protected:
  /// @brief Processes all timeouts that have expired.
  void handle_timeouts();

  // -- Error handling ---------------------------------------------------------

  /// @brief Handles errors from event processing.
  /// Called when event operations fail; subclasses may override for custom
  /// handling.
  /// @param err The error that occurred.
  virtual void handle_error(std::error_code err);

  /// @brief Checks whether the current thread is the multiplexer thread.
  /// @return True if running in the multiplexer thread.
  bool is_multiplexer_thread() {
    return (std::this_thread::get_id() == mpx_thread_id_);
  }

  /// @brief Writes binary data to the synchronization pipe for thread-safe
  /// operations. Allows external threads to queue operations safely.
  /// @param ts Arguments to serialize and send.
  /// @return Number of bytes written, or negative on error.
  template <class... Ts>
  ptrdiff_t write_to_pipe(Ts&&... ts) {
    util::byte_buffer buf;
    util::binary_serializer bs{buf};
    bs(std::forward<Ts>(ts)...);
    return write(pipe_writer_, util::as_const_bytes(buf));
  }

  /// @brief sets the TCP listening port.
  /// @param port The TCP port
  void set_tcp_port(uint16_t port) noexcept { tcp_port_ = port; }

  /// @brief sets the UDP listening port.
  /// @param port The UDP port
  void set_udp_port(uint16_t port) noexcept { udp_port_ = port; }

private:
  uint16_t tcp_port_{0};               ///< TCP Listening port
  uint16_t udp_port_{0};               ///< UDP Listening port
  manager_map managers_;               ///< Active socket managers
  std::atomic_size_t num_managers_{0}; ///< Readable from any thread
  util::config cfg_;                   ///< Configuration

  // thread context
  std::thread mpx_thread_;                     ///< The multiplexer thread
  std::atomic<std::thread::id> mpx_thread_id_; ///< ID of multiplexer thread

protected:
  std::atomic_bool shutting_down_{false}; ///< Shutdown flag
  std::atomic_bool running_{false};       ///< Running flag
  bool initialized_{false}; ///< Whether the mpx has been initialized

private:
  // pipe for synchronous access to mpx
  pipe_socket pipe_writer_{invalid_socket_id}; ///< Write end of sync pipe
  pipe_socket pipe_reader_{invalid_socket_id}; ///< Read end of sync pipe

  // timeout handling
  timeout_entry_set timeouts_;          ///< Scheduled timeouts
  std::uint64_t current_timeout_id_{0}; ///< Next timeout ID

protected:
  optional_timepoint current_timeout_{std::nullopt}; ///< Next timeout
};

using multiplexer_base_ptr = std::shared_ptr<multiplexer_base>;

} // namespace net::detail
