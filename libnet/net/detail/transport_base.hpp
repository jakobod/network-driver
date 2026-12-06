/**
 *  @author    Jakob Otto
 *  @file      transport.hpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#pragma once

#include "net/fwd.hpp"

#include "net/receive_policy.hpp"

#include "util/assert.hpp"
#include "util/byte_buffer.hpp"
#include "util/config.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <system_error>

namespace net::detail {

/// @brief Base class for layered transport protocols.
/// Provides a generic transport layer abstraction with buffer management
/// for both reading and writing operations. Derived classes implement
/// specific protocol handling (TCP, UDP, etc.) and can stack multiple
/// protocol layers on top of this base.
class transport_base {
public:
  /// @brief Initializes the transport_base layer with configuration.
  /// Sets up tuneable parameters from the configuration object.
  /// @param cfg The configuration object with transport_base settings.
  /// @return util::error::wrong_type if a setting has another type than an
  /// integer, std::errc::invalid_argument if a setting is negative, success
  /// otherwise.
  [[nodiscard]] std::error_code init(const util::config& cfg) {
    struct setting {
      const char* key;
      std::int64_t fallback;
      size_t* member;
    };
    const setting settings[] = {
      {"transport.max-consecutive-fetches", 10, &max_consecutive_fetches_},
      {"transport.max-consecutive-reads", 20, &max_consecutive_reads_},
      {"transport.max-consecutive-writes", 20, &max_consecutive_writes_},
      {"transport.max-enqueued-bytes", 10'000, &max_enqueued_bytes_},
      {"transport.max-cached-write-buffers", 10, &max_cached_write_buffers_},
    };
    for (const auto& [key, fallback, member] : settings) {
      const auto value = cfg.get_or(key, fallback);
      if (!value) {
        return value.error();
      }
      if (*value < 0) {
        return std::make_error_code(std::errc::invalid_argument);
      }
      *member = static_cast<size_t>(*value);
    }
    return {};
  }

  /// @brief Configures the read buffer for the next read operation.
  /// @param policy The receive policy specifying min and max read sizes.
  virtual void configure_next_read(receive_policy policy) noexcept = 0;

  util::byte_buffer get_buffer() {
    if (buffer_cache_.empty()) {
      return util::byte_buffer{};
    }
    auto buf = std::move(buffer_cache_.front());
    buffer_cache_.pop_front();
    return buf; // RVO?
  }

  void return_buffer(util::byte_buffer&& buf) {
    DEBUG_ONLY_ASSERT(buf.empty());
    if (buffer_cache_has_space()) {
      buffer_cache_.push_back(std::move(buf));
    }
  }

protected:
  /// @brief Returns the error of a socket call that reports failures via
  /// errno. Call it right after the socket call, before errno can change.
  /// @param res The result of the socket call, negative on failure.
  /// @return The errno value as a system error if `res` is negative, {}
  /// otherwise.
  static std::error_code call_error(std::ptrdiff_t res) noexcept {
    return (res < 0) ? std::error_code{errno, std::system_category()}
                     : std::error_code{};
  }

  /// @brief Returns the error of an io_uring completion.
  /// @param res The result of the completion, a negated errno value on
  /// failure.
  /// @return The negated result as a system error if `res` is negative, {}
  /// otherwise.
  static std::error_code completion_error(int res) noexcept {
    return (res < 0) ? std::error_code{-res, std::system_category()}
                     : std::error_code{};
  }

  bool buffer_cache_has_space() const noexcept {
    return buffer_cache_.size() < max_cached_write_buffers_;
  }

  size_t max_consecutive_fetches_ = 10;
  size_t max_consecutive_reads_ = 20;
  size_t max_consecutive_writes_ = 20;
  size_t max_enqueued_bytes_ = 16384;
  size_t max_cached_write_buffers_ = 10;

  std::deque<util::byte_buffer> buffer_cache_;
};

} // namespace net::detail
