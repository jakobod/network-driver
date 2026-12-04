/**
 *  @author    Jakob Otto
 *  @file      playground.cpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#include "net/application.hpp"
#include "net/multiplexer.hpp"
#include "net/receive_policy.hpp"

#include "net/detail/stream_transport.hpp"

#include "util/config.hpp"
#include "util/error.hpp"
#include "util/error_or.hpp"
#include "util/intrusive_ptr.hpp"
#include "util/logger.hpp"

#include <cstdlib>

namespace {

struct mirror_application {
  util::error init(auto& parent, const util::config&) {
    parent.configure_next_read(net::receive_policy::up_to(1024));
    return util::none;
  }

  net::manager_result produce(auto&) { return net::manager_result::ok; }

  bool has_more_data() const noexcept { return false; }

  net::manager_result consume(auto& parent, util::const_byte_span data) {
    parent.enqueue(data);
    return net::manager_result::ok;
  }

  net::manager_result handle_timeout(auto&, std::uint64_t) {
    return net::manager_result::ok;
  }
};

using mirror_transport
  = net::detail::event_stream_transport<mirror_application>;

static_assert(net::application<mirror_application, mirror_transport>);

} // namespace

int main(int, const char**) {
  util::config cfg;
  // try {
  //   cfg.parse("config.cfg");
  // } catch (const std::runtime_error& err) {
  //   // LOG_ERROR(err.what());
  // }
  LOG_INIT(cfg);
  auto factory = [](net::socket handle, net::detail::multiplexer_base* mpx) {
    return util::make_intrusive<mirror_transport>(
      net::socket_cast<net::stream_socket>(handle), mpx);
  };
  auto res = net::make_multiplexer(std::move(factory), cfg);
  if ([[maybe_unused]] auto err = util::get_error(res)) {
    LOG_ERROR("Failed to create multiplexer: ", *err);
    return EXIT_FAILURE;
  }
  auto mpx = std::get<net::multiplexer_ptr>(res);
  mpx->start();

  // std::string dummy;
  // std::getline(std::cin, dummy);

  mpx->shutdown();
  mpx->join();
  return EXIT_SUCCESS;
}
