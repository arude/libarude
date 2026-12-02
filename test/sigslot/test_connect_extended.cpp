///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Slots handed their own connection.
///

#include "arude/sigslot/collector.hpp"
#include "arude/sigslot/connection.hpp"
#include "arude/sigslot/group.hpp"
#include "arude/sigslot/sig.hpp"
#include "arude/sigslot/thread_policy.hpp"

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

TEMPLATE_TEST_CASE(
  "sigslot extended slot disconnects itself",
  "[sigslot][connect_extended]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto seen = std::vector<int>{};
  auto signal = arude::sigslot::sig<void(int), arude::sigslot::discard, TestType>{};
  const auto connection = signal.connect_extended(
    [&seen](arude::sigslot::connection& self, int value) -> void
    {
      seen.push_back(value);
      if(value == 0)
      {
        self.disconnect();
      }
    });

  signal(1);
  signal(0);
  signal(2);
  CHECK(seen == std::vector{1, 0});
  CHECK_FALSE(connection.connected());
}

TEMPLATE_TEST_CASE(
  "sigslot extended slot is handed the connection connect returned",
  "[sigslot][connect_extended]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto handed = arude::sigslot::connection{};
  auto signal = arude::sigslot::sig<void(), arude::sigslot::discard, TestType>{};
  const auto returned =
    signal.connect_extended([&handed](const arude::sigslot::connection& self) -> void { handed = self; });

  signal();
  CHECK(handed == returned);
}

TEMPLATE_TEST_CASE(
  "sigslot extended slot returns and takes options",
  "[sigslot][connect_extended]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto signal = arude::sigslot::sig<std::string(), arude::sigslot::to_vector, TestType>{};
  const auto plain = signal.connect([] -> std::string { return "plain"; });
  const auto extended = signal.connect_extended(
    [](arude::sigslot::connection& self) -> std::string
    {
      self.block();
      return "extended";
    },
    arude::sigslot::group{-1});

  CHECK(signal() == std::vector<std::string>{"extended", "plain"});
  CHECK(signal() == std::vector<std::string>{"plain"});
}
