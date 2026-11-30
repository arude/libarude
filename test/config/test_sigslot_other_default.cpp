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
/// link.
///

#include "arude/sigslot/thread_policy.hpp"

#include <catch2/catch_test_macros.hpp>

#include <type_traits>

#if (defined ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT)
const int arude::sigslot::detail::library_built_with_sigslot_single_thread_default = 0;
#else
const int arude::sigslot::detail::library_built_without_sigslot_single_thread_default = 0;
#endif // #if (defined ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT)

TEST_CASE("sigslot default thread policy follows the macro", "[sigslot][thread_policy]")
{
#if (defined ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT)
  STATIC_REQUIRE(std::is_same_v<arude::sigslot::default_thread_policy_t, arude::sigslot::single_thread>);
#else
  STATIC_REQUIRE(std::is_same_v<arude::sigslot::default_thread_policy_t, arude::sigslot::multi_thread>);
#endif // #if (defined ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT)
}
