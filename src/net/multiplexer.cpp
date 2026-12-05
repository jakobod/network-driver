/**
 *  @author    Jakob Otto
 *  @file      multiplexer_base.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/multiplexer.hpp"

#include "util/logger.hpp"

namespace net {

std::expected<multiplexer_ptr, std::error_code>
make_multiplexer(multiplexer::manager_factory factory,
                 const util::config& cfg) {
  LOG_TRACE();
  auto mpx = std::make_shared<multiplexer>();
  if (auto err = mpx->init(std::move(factory), cfg)) {
    return std::unexpected{err};
  }
  return mpx;
}

} // namespace net
