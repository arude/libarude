///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Proves the standalone Asio that is fetched unless ARUDE_NO_NET is set
/// compiles, links and runs here, before anything in libarude is built on it.
///

#include <asio/io_context.hpp>
#include <asio/post.hpp>
#include <catch2/catch_test_macros.hpp>

SCENARIO("standalone Asio runs a posted handler", "[net][asio]")
{
  GIVEN("an io_context with a handler posted to it")
  {
    auto context = asio::io_context{};
    auto ran = false;
    asio::post(context, [&ran] -> void { ran = true; });

    WHEN("the context is run")
    {
      const auto handlers = context.run();

      THEN("the handler has run, and it was the only one")
      {
        REQUIRE(ran);
        REQUIRE(handlers == 1);
      }
    }
  }
}
