///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The signal itself. The scenarios named after an old defect reproduce a bug
/// found in the implementation this one replaces, so that it cannot return.
///

#include "arude/sigslot/collector.hpp"
#include "arude/sigslot/connection.hpp"
#include "arude/sigslot/sig.hpp"
#include "arude/sigslot/thread_policy.hpp"

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cstddef>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace
{

///
/// A signal of the given signature, with the default collector and the
/// policy under test.
///
template<typename Signature, typename Policy>
using sig_t = arude::sigslot::sig<Signature, arude::sigslot::default_collector_policy_t, Policy>;

///
/// Whether a type is complete, which a sig whose parameters are refused is not.
///
template<typename T>
concept complete_c = requires { sizeof(T); };

///
/// Records its own destruction, so a test can see when a slot's captures go.
///
class destruction_probe final
{
public:
  explicit destruction_probe(bool& destroyed)
    : destroyed_{&destroyed}
  {
  }

  destruction_probe(const destruction_probe& other) = default;

  destruction_probe(destruction_probe&& other) noexcept
    : destroyed_{std::exchange(other.destroyed_, nullptr)}
  {
  }

  ~destruction_probe()
  {
    if(destroyed_ != nullptr)
    {
      *destroyed_ = true;
    }
  }

  auto operator=(const destruction_probe&) -> destruction_probe& = delete;
  auto operator=(destruction_probe&&) -> destruction_probe& = delete;

private:
  bool* destroyed_;
};

} // namespace

TEST_CASE("sigslot sig refuses what it cannot support", "[sigslot][sig]")
{
  STATIC_REQUIRE(complete_c<arude::sigslot::sig<void(int)>>);
  STATIC_REQUIRE(complete_c<arude::sigslot::sig<int(const std::string&, int&)>>);

  STATIC_REQUIRE_FALSE(complete_c<arude::sigslot::sig<int&()>>);
  STATIC_REQUIRE_FALSE(complete_c<arude::sigslot::sig<void(std::string&&)>>);
  STATIC_REQUIRE_FALSE(complete_c<arude::sigslot::sig<void(), arude::sigslot::to_vector>>);
  STATIC_REQUIRE_FALSE(complete_c<arude::sigslot::sig<void(), int>>);
}

TEST_CASE("sigslot sig default thread policy and collector", "[sigslot][sig]")
{
  STATIC_REQUIRE(
    std::is_same_v<
      arude::sigslot::sig<void()>,
      arude::sigslot::
        sig<void(), arude::sigslot::default_collector_policy_t, arude::sigslot::default_thread_policy_t>>);
  STATIC_REQUIRE(std::is_void_v<arude::sigslot::sig<void(int)>::result_t>);
  STATIC_REQUIRE(std::is_same_v<arude::sigslot::sig<int(int)>::result_t, std::vector<int>>);
}

TEST_CASE("sigslot sig connects through a const reference but emits only through a mutable one", "[sigslot][sig]")
{
  STATIC_REQUIRE(std::is_invocable_v<arude::sigslot::sig<void(int)>&, int>);
  STATIC_REQUIRE_FALSE(std::is_invocable_v<const arude::sigslot::sig<void(int)>&, int>);
  STATIC_REQUIRE_FALSE(std::is_copy_constructible_v<arude::sigslot::sig<void(int)>>);
  STATIC_REQUIRE(std::is_nothrow_move_constructible_v<arude::sigslot::sig<void(int)>>);
}

TEMPLATE_TEST_CASE(
  "sigslot sig calls its slots in order", "[sigslot][sig]", arude::sigslot::single_thread, arude::sigslot::multi_thread)
{
  SECTION("Void")
  {
    auto signal = sig_t<void(int), TestType>{};
    auto seen = std::vector<int>{};
    const auto& subscriber = signal;
    const auto first = subscriber.connect([&seen](int value) -> void { seen.push_back(value); });
    const auto second = subscriber.connect([&seen](int value) -> void { seen.push_back(value * 10); });

    signal(4);
    CHECK(seen == std::vector{4, 40});
  }

  SECTION("Non-void returns every result")
  {
    auto signal = sig_t<int(int), TestType>{};
    CHECK(signal(1).empty());

    const auto first = signal.connect([](int value) -> int { return value + 1; });
    const auto second = signal.connect([](int value) -> int { return value + 2; });
    CHECK(signal(1) == std::vector{2, 3});
  }

  SECTION("A move-only callable")
  {
    auto signal = sig_t<int(), TestType>{};
    const auto connection = signal.connect([value = std::make_unique<int>(7)] -> int { return *value; });
    CHECK(signal() == std::vector{7});
  }
}

TEMPLATE_TEST_CASE(
  "sigslot sig old defect: an argument moved into the first slot",
  "[sigslot][sig]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto signal = sig_t<std::size_t(std::string), TestType>{};
  const auto first = signal.connect(
    [](std::string text) -> std::size_t
    {
      const auto taken = std::move(text);
      return taken.size();
    });
  const auto second = signal.connect([](const std::string& text) -> std::size_t { return text.size(); });

  CHECK(signal(std::string{"hello"}) == std::vector<std::size_t>{5, 5});
}

TEMPLATE_TEST_CASE(
  "sigslot sig old defect: disconnecting after the signal moved",
  "[sigslot][sig]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto calls = 0;
  auto original = std::make_unique<sig_t<void(), TestType>>();
  auto connection = original->connect([&calls] -> void { ++calls; });

  auto moved = std::move(*original);
  original.reset();

  moved();
  CHECK(calls == 1);
  CHECK(connection.disconnect());
  moved();
  CHECK(calls == 1);
}

TEMPLATE_TEST_CASE(
  "sigslot sig old defect: unblocking after disconnect_all",
  "[sigslot][sig]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto calls = 0;
  auto signal = sig_t<void(), TestType>{};
  auto connection = signal.connect([&calls] -> void { ++calls; });

  connection.block();
  signal.disconnect_all();
  CHECK(connection.unblock());

  signal();
  CHECK(calls == 0);
  CHECK_FALSE(connection.connected());
}

TEMPLATE_TEST_CASE(
  "sigslot sig old defect: connecting from a slot",
  "[sigslot][sig]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto outer_calls = 0;
  auto inner_calls = 0;
  auto signal = sig_t<void(), TestType>{};
  auto inner = arude::sigslot::connection{};
  const auto outer = signal.connect(
    [&]() -> void
    {
      ++outer_calls;
      if(outer_calls == 1)
      {
        inner = signal.connect([&inner_calls] -> void { ++inner_calls; });
      }
    });

  signal();
  CHECK(outer_calls == 1);
  CHECK(inner_calls == 0);

  signal();
  CHECK(outer_calls == 2);
  CHECK(inner_calls == 1);
}

TEMPLATE_TEST_CASE(
  "sigslot sig old defect: emitting again from a slot that disconnected itself",
  "[sigslot][sig]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto later_calls = 0;
  auto signal = sig_t<void(int), TestType>{};
  auto self = arude::sigslot::connection{};
  self = signal.connect(
    [&](int depth) -> void
    {
      if(depth == 0)
      {
        self.disconnect();
        signal(1);
      }
    });
  const auto later = signal.connect([&later_calls](int) -> void { ++later_calls; });

  signal(0);
  CHECK(later_calls == 2);
}

TEMPLATE_TEST_CASE(
  "sigslot sig old defect: empty() counting disconnected slots",
  "[sigslot][sig]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto signal = sig_t<void(), TestType>{};
  CHECK(signal.empty());
  CHECK(signal.size() == 0);

  auto first = signal.connect([] -> void {});
  auto second = signal.connect([] -> void {});
  CHECK(signal.size() == 2);

  second.block();
  CHECK(signal.size() == 2);

  CHECK(first.disconnect());
  CHECK_FALSE(first.disconnect());
  CHECK(signal.size() == 1);
  CHECK_FALSE(signal.empty());

  signal.disconnect_all();
  CHECK(signal.empty());
  CHECK_FALSE(second.connected());
}

TEMPLATE_TEST_CASE(
  "sigslot sig skips a slot disconnected or blocked during the emission",
  "[sigslot][sig]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto later_calls = 0;
  auto signal = sig_t<void(), TestType>{};
  auto later = arude::sigslot::connection{};
  const auto first = signal.connect([&later] -> void { later.block(); });
  later = signal.connect([&later_calls] -> void { ++later_calls; });

  signal();
  CHECK(later_calls == 0);
  CHECK(later.connected());
}

TEMPLATE_TEST_CASE(
  "sigslot sig survives a slot that destroys it",
  "[sigslot][sig]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto later_calls = 0;
  auto signal = std::make_unique<sig_t<void(), TestType>>();
  const auto first = signal->connect([&signal] -> void { signal.reset(); });
  const auto later = signal->connect([&later_calls] -> void { ++later_calls; });

  (*signal)();

  // Destroying the signal disconnected every slot, so the later one is
  // skipped rather than called through a dangling signal.
  CHECK(signal == nullptr);
  CHECK(later_calls == 0);
  CHECK_FALSE(later.connected());
}

TEMPLATE_TEST_CASE(
  "sigslot sig propagates a throwing slot",
  "[sigslot][sig]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto later_calls = 0;
  auto signal = sig_t<void(), TestType>{};
  const auto first = signal.connect([] -> void { throw std::runtime_error{"slot failed"}; });
  const auto later = signal.connect([&later_calls] -> void { ++later_calls; });

  CHECK_THROWS_AS(signal(), std::runtime_error);
  CHECK(later_calls == 0);
  CHECK(signal.size() == 2);
  CHECK(first.connected());
}

TEMPLATE_TEST_CASE(
  "sigslot sig destroys callables when it goes",
  "[sigslot][sig]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto destroyed = false;
  auto connection = arude::sigslot::connection{};
  {
    auto signal = sig_t<void(), TestType>{};
    connection = signal.connect([probe = destruction_probe{destroyed}] -> void { std::ignore = probe; });
    CHECK_FALSE(destroyed);
  }

  CHECK(destroyed);
  CHECK_FALSE(connection.connected());
  CHECK_FALSE(connection.disconnect());
}

TEMPLATE_TEST_CASE("sigslot sig moves", "[sigslot][sig]", arude::sigslot::single_thread, arude::sigslot::multi_thread)
{
  auto calls = 0;
  auto source = sig_t<void(), TestType>{};
  const auto connection = source.connect([&calls] -> void { ++calls; });

  SECTION("Self-move keeps the slots")
  {
    auto& alias = source;
    source = std::move(alias);

    // A self-move leaves the signal as it was.
    // NOLINTNEXTLINE(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    source();
    CHECK(calls == 1);
    CHECK(connection.connected());
  }

  SECTION("A moved-from signal is empty and usable")
  {
    auto target = std::move(source);

    // The moved-from state is the test.
    // NOLINTBEGIN(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    CHECK(source.empty());
    std::ignore = source.connect([&calls] -> void { calls += 100; });
    source();
    // NOLINTEND(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
    target();
    CHECK(calls == 101);
  }

  SECTION("Move assignment disconnects the target's slots")
  {
    auto destroyed = false;
    auto target = sig_t<void(), TestType>{};
    const auto old = target.connect([probe = destruction_probe{destroyed}] -> void { std::ignore = probe; });

    target = std::move(source);
    CHECK(destroyed);
    CHECK_FALSE(old.connected());
    target();
    CHECK(calls == 1);
  }
}

TEST_CASE("sigslot sig shared between threads", "[sigslot][sig][threads]")
{
  using signal_t = arude::sigslot::sig<void(), arude::sigslot::discard, arude::sigslot::multi_thread>;

  constexpr auto thread_count = 4;
  constexpr auto iterations = 2000;

  auto signal = signal_t{};
  auto calls = std::atomic<std::size_t>{0};
  auto threads = std::vector<std::jthread>{};

  for(auto index = 0; index < thread_count; ++index)
  {
    threads.emplace_back(
      [&signal, &calls]() -> void
      {
        for(auto iteration = 0; iteration < iterations; ++iteration)
        {
          auto connection = signal.connect([&calls] -> void { calls.fetch_add(1, std::memory_order_relaxed); });
          signal();
          connection.block();
          signal();
          connection.unblock();
          connection.disconnect();
        }
      });
  }
  threads.clear();

  // Each thread's own slot was connected and unblocked for its first emission,
  // so at least that many calls happened; the exact count depends on overlap.
  CHECK(calls.load() >= static_cast<std::size_t>(thread_count * iterations));
  CHECK(signal.empty());
}
