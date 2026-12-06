/**
 *  @author    Jakob Otto
 *  @file      multiplexer_impl.hpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released
 under
 *             the GNU GPL3 License.
 */

#pragma once

#if defined(LIB_NET_URING)

#  include "net/fwd.hpp"
#  include "util/fwd.hpp"

#  include "net/detail/multiplexer_base.hpp"
#  include "net/detail/uring_manager.hpp"

#  include <array>
#  include <cstdint>
#  include <expected>
#  include <functional>
#  include <span>
#  include <system_error>
#  include <unordered_map>
#  include <vector>

#  include <liburing.h>

namespace net::detail {

/// @brief Event multiplexer using Linux io_uring backend.
/// Implements the multiplexer interface for Linux systems using io_uring
/// for scalable I/O submission and completion handling. Only available when
/// LIB_NET_URING is defined during compilation.
class uring_multiplexer : public multiplexer_base {
  /// @brief Maximum queue depth for pending operations.
  static constexpr std::size_t max_uring_depth = 32;

public:
  /// @brief Factory function type for creating io_uring-specific managers.
  using manager_factory
    = std::function<uring_manager_ptr(net::socket, uring_multiplexer*)>;

  // -- constructors, destructors -------------------------------------------

  /// @brief Default constructs a uring multiplexer.
  uring_multiplexer() = default;

  /// @brief Destructs the uring multiplexer and closes the io_uring instance.
  virtual ~uring_multiplexer();

  /// @brief Initializes the uring multiplexer with the given configuration.
  /// Creates an io_uring and sets up event monitoring.
  /// @param factory Factory function for creating uring managers.
  /// @param cfg Configuration parameters for the multiplexer.
  /// @return An error on failure, success otherwise.
  [[nodiscard]] std::error_code init(manager_factory factory,
                                     const util::config& cfg);

  // -- IO Operation Submission ------------------------------------------------

  io_uring_sqe* prepare_submission(uring_manager_ptr mgr, operation op);

  std::pair<bool, uint64_t> submit_accept(uring_manager& mgr,
                                          bool multishot = false);

  std::pair<bool, uint64_t> submit_poll_read(uring_manager& mgr,
                                             bool multishot = false);

  std::pair<bool, uint64_t> submit_poll_write(uring_manager& mgr,
                                              bool multishot = false);

  std::pair<bool, uint64_t> submit_read(uring_manager& mgr,
                                        util::byte_span read_buffer);

  std::pair<bool, uint64_t> submit_write(uring_manager& mgr,
                                         util::byte_span write_buffer);

  std::pair<bool, uint64_t> submit_readv(uring_manager& mgr,
                                         std::span<iovec> read_vecs);

  std::pair<bool, uint64_t> submit_writev(uring_manager& mgr,
                                          std::span<iovec> write_vecs);

  std::pair<bool, uint64_t> submit_recvmsg(uring_manager& mgr,
                                           msghdr& read_msghdr,
                                           bool multishot = false);

  std::pair<bool, uint64_t> submit_sendmsg(uring_manager& mgr,
                                           msghdr& write_msghdr);

  // -- Interface functions ----------------------------------------------------

  /// @brief Registers a socket manager for io_uring event monitoring.
  /// Drops the manager if the multiplexer is shutting down. If the manager's
  /// init() fails, or submitting the initial operation fails, the manager is
  /// closed with that error.
  /// @param mgr The manager to register.
  /// @param initial The initial operations to monitor.
  void add(manager_base_ptr mgr, operation initial) override;

private:
  /// @brief Enables monitoring of an operation for a manager.
  /// Closes the manager with net::error::submission_failed if the manager
  /// fails to submit the operation.
  /// @param mgr The manager to modify.
  /// @param op The operation to enable (read/write).
  void enable(manager_base& mgr, operation op) override;

  /// @brief Disables monitoring of an operation for a manager.
  /// @param mgr The manager to modify.
  /// @param op The operation to disable.
  /// @param remove If true, delete the manager when no operations remain.
  void disable(manager_base& mgr, operation op, bool remove) override;

public:
  /// @brief Performs a single io_uring submission and processes completions.
  /// @param blocking If true, wait for completions; if false, return
  /// immediately.
  /// @return An error on failure, success otherwise.
  [[nodiscard]] std::error_code poll_once(bool blocking) override;

private:
  /// @brief Dispatches all completion queue entries to their handlers.
  /// Completions of closed managers are dropped.
  void handle_events();

  /// @brief Submits the cancellation of a submission.
  /// The completion of the cancellation itself belongs to the manager, which
  /// is closed when it arrives, so it is dropped.
  /// @param mgr The manager the cancelled submission belongs to.
  /// @param submission_id The id of the submission to cancel.
  /// @return True if the cancellation was submitted.
  bool submit_cancel(uring_manager& mgr, std::uint64_t submission_id);

  /// @brief Cancels the outstanding submissions of a manager, and closes it.
  /// The completions of the cancelled submissions release the manager and with
  /// it the socket. Does nothing if no manager has the handle.
  /// @param handle The socket identifier.
  void del(socket handle) override;

  /// @brief Operation that has been passed to the io_uring
  struct submission {
    uring_manager_ptr mgr; ///< Keeps the manager (and its buffers) alive
    operation op;
  };

  // Multiplexing variables
  struct io_uring uring_{}; ///< The io_uring instance

  /// Submissions without a (final) completion by their id
  std::unordered_map<std::uint64_t, submission> submissions_;

  std::uint64_t current_submission_id_{0};
};

/// @brief Shared pointer type for uring multiplexers.
using uring_multiplexer_ptr = std::shared_ptr<uring_multiplexer>;

/// @brief Factory function to create a uring multiplexer.
/// @param factory Factory function for creating managers.
/// @param cfg Configuration parameters.
/// @return The created multiplexer on success, or an error on failure.
[[nodiscard]] std::expected<uring_multiplexer_ptr, std::error_code>
make_uring_multiplexer(uring_multiplexer::manager_factory factory,
                       const util::config& cfg);

} // namespace net::detail

#endif
