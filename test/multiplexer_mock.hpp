/**
 *  @author    Jakob Otto
 *  @file      test_multiplexer.hpp
 *  @copyright Copyright 2023 Jakob Otto. All rights reserved.
 *             This file is part of the network-driver project, released under
 *             the GNU GPL3 License.
 */

#pragma once

#include "net/detail/multiplexer_base.hpp"

#include <gtest/gtest.h>
#include <system_error>

struct multiplexer_mock : public net::detail::multiplexer_base {
  void add(net::detail::manager_base_ptr, net::operation) override {}

private:
  virtual manager_map::iterator del(manager_map::iterator it) override {
    return std::next(it);
  }

public:
  void enable(net::detail::manager_base&, net::operation) override {}

  void disable(net::detail::manager_base&, net::operation, bool) override {}

  std::error_code poll_once(bool) override { return {}; }

  void handle_error(std::error_code err) override {
    FAIL() << "There should be no errors! But got: " << err << std::endl;
  }
};
