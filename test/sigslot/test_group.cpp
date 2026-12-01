///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The call order of a signal's slots: groups, and placement within a group.
///

#include "arude/sigslot/collector.hpp"
#include "arude/sigslot/connection.hpp"
#include "arude/sigslot/group.hpp"
#include "arude/sigslot/sig.hpp"
#include "arude/sigslot/thread_policy.hpp"

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace
{

///
/// A signal whose slots each return their own name, so the result is the call
/// order.
///
template<typename Policy>
using order_sig_t = arude::sigslot::sig<std::string(), arude::sigslot::to_vector, Policy>;

///
/// A slot returning a fixed name.
///
auto named(std::string name)
{
  return [name = std::move(name)] -> std::string { return name; };
}

///
/// Whether connect() accepts the given options.
///
template<typename... Options>
concept connectable_c = requires(const arude::sigslot::sig<void()>& signal, Options... options) {
  signal.connect([] -> void {}, options...);
};

} // namespace

TEST_CASE("sigslot connect accepts at most one group and one placement", "[sigslot][group]")
{
  STATIC_REQUIRE(connectable_c<>);
  STATIC_REQUIRE(connectable_c<arude::sigslot::group>);
  STATIC_REQUIRE(connectable_c<arude::sigslot::placement>);
  STATIC_REQUIRE(connectable_c<arude::sigslot::placement, arude::sigslot::group>);
  STATIC_REQUIRE_FALSE(connectable_c<arude::sigslot::group, arude::sigslot::group>);
  STATIC_REQUIRE_FALSE(connectable_c<arude::sigslot::placement, arude::sigslot::placement>);
  STATIC_REQUIRE_FALSE(connectable_c<int>);
  STATIC_REQUIRE_FALSE(std::is_convertible_v<int, arude::sigslot::group>);
}

TEMPLATE_TEST_CASE(
  "sigslot groups run in ascending order",
  "[sigslot][group]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto signal = order_sig_t<TestType>{};
  const auto connections = std::vector{
    signal.connect(named("ungrouped")),
    signal.connect(named("two"), arude::sigslot::group{2}),
    signal.connect(named("minus one"), arude::sigslot::group{-1}),
    signal.connect(named("zero"), arude::sigslot::group{0}),
    signal.connect(named("one"), arude::sigslot::group{1}),
  };

  CHECK(signal() == std::vector<std::string>{"minus one", "ungrouped", "zero", "one", "two"});
}

TEMPLATE_TEST_CASE(
  "sigslot placement within a group", "[sigslot][group]", arude::sigslot::single_thread, arude::sigslot::multi_thread)
{
  auto signal = order_sig_t<TestType>{};
  const auto connections = std::vector{
    signal.connect(named("b"), arude::sigslot::group{1}),
    signal.connect(named("c"), arude::sigslot::group{1}, arude::sigslot::at_back),
    signal.connect(named("a"), arude::sigslot::at_front, arude::sigslot::group{1}),
    signal.connect(named("before"), arude::sigslot::at_front),
    signal.connect(named("after"), arude::sigslot::group{2}, arude::sigslot::at_front),
  };

  CHECK(signal() == std::vector<std::string>{"before", "a", "b", "c", "after"});
}

TEMPLATE_TEST_CASE(
  "sigslot group order holds across disconnects and copies of the list",
  "[sigslot][group]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto signal = order_sig_t<TestType>{};
  auto low = signal.connect(named("low"), arude::sigslot::group{-5});
  const auto high = signal.connect(named("high"), arude::sigslot::group{5});

  low.disconnect();
  low = signal.connect(named("low again"), arude::sigslot::group{-5});
  CHECK(signal() == std::vector<std::string>{"low again", "high"});

  // Connecting from a slot copies the list rather than changing it in place,
  // which must place the new slot just as carefully.
  auto inner = arude::sigslot::connection{};
  const auto outer = signal.connect(
    [&signal, &inner] -> std::string
    {
      if(!inner.connected())
      {
        inner = signal.connect(named("middle"), arude::sigslot::group{0});
      }
      return "outer";
    },
    arude::sigslot::group{1});

  CHECK(signal() == std::vector<std::string>{"low again", "outer", "high"});
  CHECK(signal() == std::vector<std::string>{"low again", "middle", "outer", "high"});
}

TEMPLATE_TEST_CASE(
  "sigslot old defect: a slot connected ahead of the running one",
  "[sigslot][group]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto calls = 0;
  auto signal = arude::sigslot::sig<void(), arude::sigslot::discard, TestType>{};
  auto earlier = arude::sigslot::connection{};
  const auto running = signal.connect(
    [&] -> void
    {
      ++calls;
      if(!earlier.connected())
      {
        earlier = signal.connect([] -> void {}, arude::sigslot::group{-1});
      }
    },
    arude::sigslot::group{5});

  signal();
  CHECK(calls == 1);
}
