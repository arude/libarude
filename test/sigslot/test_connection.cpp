///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The connection handle, over a bare slot node rather than a signal, so that
/// what is under test is the handle alone.
///

#include "arude/sigslot/connection.hpp"
#include "arude/sigslot/detail/connection_node.hpp"
#include "arude/sigslot/detail/node_ptr.hpp"
#include "arude/sigslot/detail/slot_node.hpp"
#include "arude/sigslot/thread_policy.hpp"

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <utility>

namespace
{

///
/// A connection to a fresh slot that does nothing. The caller disconnects it
/// before the end of the test, which is what frees the slot.
///
template<typename Policy>
auto make_connection() -> arude::sigslot::connection
{
  const auto node = arude::sigslot::detail::make_slot_node<Policy, void()>([] -> void {});
  return arude::sigslot::connection{arude::sigslot::detail::node_ptr<arude::sigslot::detail::connection_node>{node}};
}

} // namespace

TEST_CASE("sigslot default connection refers to nothing", "[sigslot][connection]")
{
  auto empty = arude::sigslot::connection{};

  CHECK_FALSE(empty.connected());
  CHECK_FALSE(empty.blocked());
  CHECK_FALSE(empty.disconnect());
  empty.block();
  CHECK_FALSE(empty.blocked());
  CHECK_FALSE(empty.unblock());
  CHECK(empty == arude::sigslot::connection{});
}

TEMPLATE_TEST_CASE(
  "sigslot connection copies share one slot",
  "[sigslot][connection]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto original = make_connection<TestType>();
  auto copy = original;

  CHECK(copy == original);
  CHECK(copy.connected());

  SECTION("Disconnecting reports true once, whichever copy does it")
  {
    CHECK(original.disconnect());
    CHECK_FALSE(copy.disconnect());
    CHECK_FALSE(original.connected());
    CHECK_FALSE(copy.connected());
  }

  SECTION("Blocks nest across copies")
  {
    original.block();
    copy.block();
    CHECK(original.unblock());
    CHECK(copy.blocked());
    CHECK(copy.unblock());
    CHECK_FALSE(original.blocked());
    CHECK_FALSE(original.unblock());
    CHECK(original.connected());
    original.disconnect();
  }
}

TEMPLATE_TEST_CASE(
  "sigslot connections to different slots differ",
  "[sigslot][connection]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto first = make_connection<TestType>();
  auto second = make_connection<TestType>();

  CHECK_FALSE(first == second);
  CHECK(first.disconnect());
  CHECK(second.connected());
  CHECK(second.disconnect());
}

TEMPLATE_TEST_CASE(
  "sigslot connection moves and assigns",
  "[sigslot][connection]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto original = make_connection<TestType>();
  const auto reference = original;

  SECTION("A moved-from connection refers to nothing")
  {
    auto moved = std::move(original);
    CHECK(moved == reference);
    CHECK(
      original == arude::sigslot::connection{}); // NOLINT(bugprone-use-after-move): the moved-from state is the test.
    CHECK_FALSE(original.connected());           // NOLINT(bugprone-use-after-move): likewise.
  }

  SECTION("Self-assignment keeps the slot")
  {
    auto& alias = original;
    original = alias;
    CHECK(original == reference);
    original = std::move(alias);
    CHECK(original == reference);
    CHECK(original.connected());
  }

  SECTION("Assignment replaces the slot referred to")
  {
    auto other = make_connection<TestType>();
    const auto other_reference = other;
    other = original;
    CHECK(other == reference);
    CHECK(other_reference.connected());
    auto cleanup = other_reference;
    cleanup.disconnect();
  }

  auto cleanup = reference;
  CHECK(cleanup.disconnect());
}
