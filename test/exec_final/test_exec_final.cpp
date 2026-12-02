///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// A shutdown of the process-wide context with shutdown_kind::final, which
/// leaves it unable to start again for the rest of the process. That is why
/// this is an executable of its own: in the main binary it would take the
/// global context away from every test that ran after it.
///

#include "arude/exception.hpp"
#include "arude/exec/exec.hpp"

#include <catch2/catch_test_macros.hpp>

TEST_CASE("A final shutdown leaves nothing to start again", "[exec][global]")
{
  arude::exec::start(1);
  arude::exec::shutdown(arude::exec::shutdown_kind::final);

  CHECK_FALSE(arude::exec::is_running());
  REQUIRE_THROWS_AS(arude::exec::start(1), arude::exception_base);
  CHECK_FALSE(arude::exec::is_running());

  // Shutting down again, of either kind, changes nothing.
  arude::exec::shutdown();
  REQUIRE_THROWS_AS(arude::exec::start(1), arude::exception_base);
}
