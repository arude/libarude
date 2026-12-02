///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Built into its own executable, with the signals' default thread policy set
/// the other way round from the library by CMakeLists.txt, and without linking
/// the library: the mismatch check would refuse exactly that. So this file
/// defines the check's symbol itself, standing in for the library it does not
/// link, which also shows that sigslot needs nothing compiled.
///

#include "arude/sigslot.hpp"

#include <catch2/catch_test_macros.hpp>

#include <type_traits>
#include <vector>

#if (defined ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT)
extern "C" const int arude_sigslot_built_with_single_thread_default = 0;
#else
extern "C" const int arude_sigslot_built_without_single_thread_default = 0;
#endif // #if (defined ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT)

TEST_CASE("sigslot default thread policy follows the macro", "[sigslot][thread_policy]")
{
#if (defined ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT)
  STATIC_REQUIRE(std::is_same_v<arude::sigslot::default_thread_policy_t, arude::sigslot::single_thread>);
#else
  STATIC_REQUIRE(std::is_same_v<arude::sigslot::default_thread_policy_t, arude::sigslot::multi_thread>);
#endif // #if (defined ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT)
}

TEST_CASE("sigslot works from the headers alone under the other default", "[sigslot][thread_policy]")
{
  auto signal = arude::sigslot::sig<int(int)>{};
  const auto connection = signal.connect([](int value) -> int { return value + 1; });

  STATIC_REQUIRE(
    std::is_same_v<
      decltype(signal),
      arude::sigslot::
        sig<int(int), arude::sigslot::default_collector_policy_t, arude::sigslot::default_thread_policy_t>>);
  CHECK(signal(1) == std::vector{2});
  CHECK(connection.disconnect());
}
