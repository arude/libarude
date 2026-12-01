///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The scope-bound helpers: scoped_connection and scoped_block.
///

#include "arude/sigslot/collector.hpp"
#include "arude/sigslot/connection.hpp"
#include "arude/sigslot/scoped_block.hpp"
#include "arude/sigslot/scoped_connection.hpp"
#include "arude/sigslot/sig.hpp"
#include "arude/sigslot/thread_policy.hpp"

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <type_traits>
#include <utility>

TEST_CASE("sigslot scoped helpers are move-only", "[sigslot][scoped]")
{
  STATIC_REQUIRE_FALSE(std::is_copy_constructible_v<arude::sigslot::scoped_connection>);
  STATIC_REQUIRE(std::is_nothrow_move_constructible_v<arude::sigslot::scoped_connection>);
  STATIC_REQUIRE_FALSE(std::is_convertible_v<arude::sigslot::connection, arude::sigslot::scoped_connection>);
  STATIC_REQUIRE_FALSE(std::is_copy_constructible_v<arude::sigslot::scoped_block>);
  STATIC_REQUIRE(std::is_nothrow_move_constructible_v<arude::sigslot::scoped_block>);
  STATIC_REQUIRE_FALSE(std::is_convertible_v<arude::sigslot::connection, arude::sigslot::scoped_block>);
}

TEMPLATE_TEST_CASE(
  "sigslot scoped_connection", "[sigslot][scoped]", arude::sigslot::single_thread, arude::sigslot::multi_thread)
{
  auto calls = 0;
  auto signal = arude::sigslot::sig<void(), arude::sigslot::discard, TestType>{};

  SECTION("Disconnects at the end of the scope")
  {
    auto plain = arude::sigslot::connection{};
    {
      const auto scoped = arude::sigslot::scoped_connection{signal.connect([&calls] -> void { ++calls; })};
      plain = scoped.get();
      signal();
    }
    signal();
    CHECK(calls == 1);
    CHECK_FALSE(plain.connected());
  }

  SECTION("Moving hands over the responsibility")
  {
    auto outer = arude::sigslot::scoped_connection{};
    {
      auto inner = arude::sigslot::scoped_connection{signal.connect([&calls] -> void { ++calls; })};
      outer = std::move(inner);
    }
    signal();
    CHECK(calls == 1);
    CHECK(outer.get().connected());
  }

  SECTION("Move assignment disconnects what was held")
  {
    auto first = arude::sigslot::scoped_connection{signal.connect([&calls] -> void { calls += 1; })};
    const auto first_plain = first.get();
    first = arude::sigslot::scoped_connection{signal.connect([&calls] -> void { calls += 10; })};
    signal();
    CHECK(calls == 10);
    CHECK_FALSE(first_plain.connected());
  }

  SECTION("A self-move keeps the connection")
  {
    auto scoped = arude::sigslot::scoped_connection{signal.connect([&calls] -> void { ++calls; })};
    auto& alias = scoped;
    scoped = std::move(alias);
    signal();
    CHECK(calls == 1);
  }

  SECTION("Release gives up responsibility")
  {
    auto released = arude::sigslot::connection{};
    {
      auto scoped = arude::sigslot::scoped_connection{signal.connect([&calls] -> void { ++calls; })};
      released = scoped.release();
    }
    signal();
    CHECK(calls == 1);
    CHECK(released.disconnect());
  }

  SECTION("Blocking through the connection it holds")
  {
    const auto scoped = arude::sigslot::scoped_connection{signal.connect([&calls] -> void { ++calls; })};
    scoped.get().block();
    signal();
    CHECK(scoped.get().unblock());
    signal();
    CHECK(calls == 1);
  }

  SECTION("Disconnecting early")
  {
    auto scoped = arude::sigslot::scoped_connection{signal.connect([&calls] -> void { ++calls; })};
    CHECK(scoped.disconnect());
    CHECK_FALSE(scoped.disconnect());
    signal();
    CHECK(calls == 0);
  }
}

TEMPLATE_TEST_CASE(
  "sigslot scoped_connection outlives its signal",
  "[sigslot][scoped]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto scoped = arude::sigslot::scoped_connection{};
  auto block = arude::sigslot::scoped_block{};
  {
    auto signal = arude::sigslot::sig<void(), arude::sigslot::discard, TestType>{};
    scoped = arude::sigslot::scoped_connection{signal.connect([] -> void {})};
    block = arude::sigslot::scoped_block{scoped.get()};
  }
  CHECK_FALSE(scoped.get().connected());
  CHECK_FALSE(scoped.disconnect());
}

TEMPLATE_TEST_CASE(
  "sigslot scoped_block", "[sigslot][scoped]", arude::sigslot::single_thread, arude::sigslot::multi_thread)
{
  auto calls = 0;
  auto signal = arude::sigslot::sig<void(), arude::sigslot::discard, TestType>{};
  const auto connection = signal.connect([&calls] -> void { ++calls; });

  SECTION("Blocks until the end of the scope")
  {
    {
      const auto block = arude::sigslot::scoped_block{connection};
      signal();
      CHECK(connection.blocked());
    }
    signal();
    CHECK(calls == 1);
    CHECK_FALSE(connection.blocked());
  }

  SECTION("Blocks nest")
  {
    {
      const auto outer = arude::sigslot::scoped_block{connection};
      {
        const auto inner = arude::sigslot::scoped_block{connection};
      }
      signal();
      CHECK(calls == 0);
    }
    signal();
    CHECK(calls == 1);
  }

  SECTION("Moving hands over the block")
  {
    auto outer = arude::sigslot::scoped_block{};
    {
      auto inner = arude::sigslot::scoped_block{connection};
      outer = std::move(inner);
    }
    signal();
    CHECK(calls == 0);
    CHECK(outer.unblock());
    CHECK_FALSE(outer.unblock());
    signal();
    CHECK(calls == 1);
  }

  SECTION("A self-move keeps the block")
  {
    auto block = arude::sigslot::scoped_block{connection};
    auto& alias = block;
    block = std::move(alias);
    signal();
    CHECK(calls == 0);
  }

  SECTION("Move assignment removes the block held")
  {
    auto other_calls = 0;
    const auto other = signal.connect([&other_calls] -> void { ++other_calls; });
    auto block = arude::sigslot::scoped_block{connection};
    block = arude::sigslot::scoped_block{other};
    signal();
    CHECK(calls == 1);
    CHECK(other_calls == 0);
  }
}
