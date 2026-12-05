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
#include "arude/sigslot/void_result.hpp"

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cstddef>
#include <memory>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace
{

///
/// A signal of the given signature, with the default collector and the
/// policy under test. Not named sig_t: macOS declares a global sig_t in
/// <signal.h>, which makes that name ambiguous here.
///
template<typename Signature, typename Policy>
using policy_sig_t = arude::sigslot::sig<Signature, arude::sigslot::default_collector_policy_t, Policy>;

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

///
/// A collector returning a reference into the results, which would dangle once
/// the emission returned.
///
struct first_by_reference final
{
  auto operator()(std::ranges::input_range auto& results) const -> decltype(auto) { return *results.begin(); }
};

///
/// Whether connect() accepts the callable as an lvalue.
///
template<typename F>
concept connectable_lvalue_c =
  requires(const arude::sigslot::sig<void()>& signal, F& callable) { signal.connect(callable); };

///
/// Connects to a signal from its destructor, which a capture may well do while
/// the signal disconnects it.
///
template<typename Signal>
class reconnects_on_destruction final
{
public:
  reconnects_on_destruction(Signal& signal, arude::sigslot::connection& escaped, std::shared_ptr<int> resource)
    : signal_{&signal}
    , escaped_{&escaped}
    , resource_{std::move(resource)}
  {
  }

  reconnects_on_destruction(const reconnects_on_destruction&) = delete;
  reconnects_on_destruction(reconnects_on_destruction&&) = delete;
  auto operator=(const reconnects_on_destruction&) -> reconnects_on_destruction& = delete;
  auto operator=(reconnects_on_destruction&&) -> reconnects_on_destruction& = delete;

  ~reconnects_on_destruction()
  {
    *escaped_ = signal_->connect([resource = resource_] -> void { std::ignore = resource; });
  }

private:
  Signal* signal_;
  arude::sigslot::connection* escaped_;
  std::shared_ptr<int> resource_;
};

///
/// A callable whose copy throws, to show that a failed connect() leaves the
/// signal as it was.
///
class throws_on_copy final
{
public:
  throws_on_copy() = default;
  throws_on_copy(const throws_on_copy& /*other*/) { throw std::runtime_error{"copy failed"}; }
  throws_on_copy(throws_on_copy&&) noexcept = default;
  ~throws_on_copy() = default;
  auto operator=(const throws_on_copy&) -> throws_on_copy& = delete;
  auto operator=(throws_on_copy&&) -> throws_on_copy& = delete;

  auto operator()() const -> void {}
};

///
/// A result a caller must not drop, returned to a void signal, which drops it.
///
struct [[nodiscard]] status final
{
  int code = 0;
};

///
/// How many counted_counter objects have been destroyed. A slot's counters go
/// with its node, so this rises exactly when a signal frees what is left of a
/// disconnected slot.
///
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
auto counters_destroyed = std::size_t{0};

///
/// A single-threaded counter that records its own destruction.
///
class counted_counter final
{
public:
  explicit counted_counter(const std::size_t value)
    : value_{value}
  {
  }

  counted_counter(const counted_counter&) = delete;
  counted_counter(counted_counter&&) = delete;

  ~counted_counter() { ++counters_destroyed; }

  auto operator=(const counted_counter&) -> counted_counter& = delete;
  auto operator=(counted_counter&&) -> counted_counter& = delete;

  [[nodiscard]] auto value() const -> std::size_t { return value_; }

  auto value(const std::size_t value) -> void { value_ = value; }

private:
  std::size_t value_;
};

///
/// A single-threaded policy whose counters record their destruction, so a test
/// can see when a slot's node is freed.
///
struct counting_policy final
{
  using counter_t = counted_counter;
  using mutex_t = arude::sigslot::single_thread::mutex_t;

  static auto load(const counter_t& counter) -> std::size_t { return counter.value(); }

  static auto exchange(counter_t& counter, const std::size_t value) -> std::size_t
  {
    const auto previous = counter.value();
    counter.value(value);
    return previous;
  }

  static auto increment(counter_t& counter) -> void { counter.value(counter.value() + 1); }

  static auto decrement(counter_t& counter) -> std::size_t
  {
    counter.value(counter.value() - 1);
    return counter.value();
  }

  static auto increment_if_nonzero(counter_t& counter) -> bool
  {
    if(counter.value() == 0)
    {
      return false;
    }
    increment(counter);
    return true;
  }

  static auto decrement_if_nonzero(counter_t& counter) -> bool
  {
    if(counter.value() == 0)
    {
      return false;
    }
    std::ignore = decrement(counter);
    return true;
  }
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
  STATIC_REQUIRE_FALSE(complete_c<arude::sigslot::sig<int(), first_by_reference>>);
  STATIC_REQUIRE_FALSE(complete_c<arude::sigslot::sig<arude::sigslot::void_result()>>);
  STATIC_REQUIRE_FALSE(complete_c<arude::sigslot::sig<std::nullopt_t()>>);
  STATIC_REQUIRE_FALSE(complete_c<arude::sigslot::sig<std::in_place_t()>>);
}

TEMPLATE_TEST_CASE(
  "sigslot sig is unchanged when connect throws",
  "[sigslot][sig]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto calls = 0;
  auto signal = policy_sig_t<void(), TestType>{};
  const auto existing = signal.connect([&calls] -> void { ++calls; });
  const auto callable = throws_on_copy{};

  CHECK_THROWS_AS(std::ignore = signal.connect(callable), std::runtime_error);
  CHECK(signal.size() == 1);
  signal();
  CHECK(calls == 1);
}

TEMPLATE_TEST_CASE(
  "sigslot sig return types", "[sigslot][sig]", arude::sigslot::single_thread, arude::sigslot::multi_thread)
{
  SECTION("Move-only, with each collector that keeps results")
  {
    auto collected = arude::sigslot::sig<std::unique_ptr<int>(), arude::sigslot::to_vector, TestType>{};
    auto latest = arude::sigslot::sig<std::unique_ptr<int>(), arude::sigslot::last, TestType>{};
    auto dropped = arude::sigslot::sig<std::unique_ptr<int>(), arude::sigslot::discard, TestType>{};
    const auto make = [] -> std::unique_ptr<int> { return std::make_unique<int>(7); };
    const auto first = collected.connect(make);
    const auto second = latest.connect(make);
    const auto third = dropped.connect(make);

    const auto all = collected();
    REQUIRE(all.size() == 1);
    CHECK(*all.front() == 7);
    CHECK(latest().transform([](const std::unique_ptr<int>& value) -> int { return *value; }) == 7);
    dropped();
  }

  SECTION("A slot returning a type convertible to R")
  {
    auto signal = arude::sigslot::sig<long(), arude::sigslot::to_vector, TestType>{};
    const auto connection = signal.connect([] -> int { return 3; });
    CHECK(signal() == std::vector{3L});
  }

  SECTION("A void signal drops a [[nodiscard]] result")
  {
    auto calls = 0;
    auto signal = policy_sig_t<void(), TestType>{};
    const auto connection = signal.connect(
      [&calls] -> status
      {
        ++calls;
        return {1};
      });
    signal();
    CHECK(calls == 1);
  }
}

TEMPLATE_TEST_CASE(
  "sigslot sig reference parameters", "[sigslot][sig]", arude::sigslot::single_thread, arude::sigslot::multi_thread)
{
  SECTION("A non-const reference reaches the caller's object")
  {
    auto signal = policy_sig_t<void(int&), TestType>{};
    const auto first = signal.connect([](int& value) -> void { value += 1; });
    const auto second = signal.connect([](int& value) -> void { value *= 10; });
    auto value = 1;
    signal(value);
    CHECK(value == 20);
  }

  SECTION("A slot may change a by-value parameter for the slots after it")
  {
    auto seen = std::vector<int>{};
    auto signal = policy_sig_t<void(int), TestType>{};
    const auto first = signal.connect([](int& value) -> void { value = 5; });
    const auto second = signal.connect([&seen](int value) -> void { seen.push_back(value); });
    signal(1);
    CHECK(seen == std::vector{5});
  }

  SECTION("A const reference")
  {
    auto signal = arude::sigslot::sig<std::size_t(const std::string&), arude::sigslot::sum, TestType>{};
    const auto first = signal.connect([](const std::string& text) -> std::size_t { return text.size(); });
    const auto second = signal.connect([](const std::string& text) -> std::size_t { return text.size(); });
    CHECK(signal("four") == 8);
  }
}

TEST_CASE("sigslot sig refuses a move-only callable passed as an lvalue", "[sigslot][sig]")
{
  const auto copyable = [] -> void {};
  // The analyser loses the callable once it moves into the slot, which the
  // signal's dtor frees; LeakSanitizer is what holds that.
  // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks)
  auto move_only = [value = std::make_unique<int>(0)] -> void { std::ignore = value; };

  STATIC_REQUIRE(connectable_lvalue_c<decltype(copyable)>);
  STATIC_REQUIRE_FALSE(connectable_lvalue_c<decltype(move_only)>);

  const auto signal = arude::sigslot::sig<void()>{};
  const auto connection = signal.connect(std::move(move_only));
  CHECK(connection.connected());
}

TEMPLATE_TEST_CASE(
  "sigslot sig const connections still disconnect and block",
  "[sigslot][sig]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto calls = 0;
  auto signal = policy_sig_t<void(), TestType>{};
  const auto connection = signal.connect([&calls] -> void { ++calls; });

  connection.block();
  signal();
  CHECK(connection.unblock());
  signal();
  CHECK(connection.disconnect());
  signal();
  CHECK(calls == 1);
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
    auto signal = policy_sig_t<void(int), TestType>{};
    auto seen = std::vector<int>{};
    const auto& subscriber = signal;
    const auto first = subscriber.connect([&seen](int value) -> void { seen.push_back(value); });
    const auto second = subscriber.connect([&seen](int value) -> void { seen.push_back(value * 10); });

    signal(4);
    CHECK(seen == std::vector{4, 40});
  }

  SECTION("Non-void returns every result")
  {
    auto signal = policy_sig_t<int(int), TestType>{};
    CHECK(signal(1).empty());

    const auto first = signal.connect([](int value) -> int { return value + 1; });
    const auto second = signal.connect([](int value) -> int { return value + 2; });
    CHECK(signal(1) == std::vector{2, 3});
  }

  SECTION("A move-only callable")
  {
    auto signal = policy_sig_t<int(), TestType>{};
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
  auto signal = policy_sig_t<std::size_t(std::string), TestType>{};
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
  auto original = std::make_unique<policy_sig_t<void(), TestType>>();
  const auto connection = original->connect([&calls] -> void { ++calls; });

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
  auto signal = policy_sig_t<void(), TestType>{};
  const auto connection = signal.connect([&calls] -> void { ++calls; });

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
  auto signal = policy_sig_t<void(), TestType>{};
  auto inner = arude::sigslot::connection{};
  const auto outer = signal.connect(
    [&] -> void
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
  auto signal = policy_sig_t<void(int), TestType>{};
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
  auto signal = policy_sig_t<void(), TestType>{};
  CHECK(signal.empty());
  CHECK(signal.size() == 0);

  const auto first = signal.connect([] -> void {});
  const auto second = signal.connect([] -> void {});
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
  auto signal = policy_sig_t<void(), TestType>{};
  auto later = arude::sigslot::connection{};
  const auto first = signal.connect([&later] -> void { later.block(); });
  later = signal.connect([&later_calls] -> void { ++later_calls; });

  signal();
  CHECK(later_calls == 0);
  CHECK(later.connected());
}

TEMPLATE_TEST_CASE(
  "sigslot sig skips a later slot disconnected during the emission",
  "[sigslot][sig]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto later_calls = 0;
  auto signal = policy_sig_t<void(), TestType>{};
  auto later = arude::sigslot::connection{};
  const auto first = signal.connect([&later] -> void { later.disconnect(); });
  later = signal.connect([&later_calls] -> void { ++later_calls; });

  signal();
  CHECK(later_calls == 0);
  CHECK_FALSE(later.connected());
}

TEMPLATE_TEST_CASE(
  "sigslot sig propagates a slot that disconnects itself and then throws",
  "[sigslot][sig]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto destroyed = false;
  auto signal = policy_sig_t<void(), TestType>{};
  const auto connection = signal.connect_extended(
    [probe = destruction_probe{destroyed}](const arude::sigslot::connection& self) -> void
    {
      std::ignore = probe;
      self.disconnect();
      throw std::runtime_error{"slot failed"};
    });

  CHECK_THROWS_AS(signal(), std::runtime_error);
  CHECK(destroyed);
  CHECK(signal.empty());
  CHECK_NOTHROW(signal());
}

TEMPLATE_TEST_CASE(
  "sigslot sig disconnects a slot connected while it is destroyed",
  "[sigslot][sig]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  using signal_t = policy_sig_t<void(), TestType>;

  auto escaped = arude::sigslot::connection{};
  auto resource = std::make_shared<int>(0);
  const auto observer = std::weak_ptr<int>{resource};
  {
    auto signal = signal_t{};
    std::ignore = signal.connect(
      [reconnect = std::make_unique<reconnects_on_destruction<signal_t>>(signal, escaped, std::move(resource))] -> void
      { std::ignore = reconnect; });
  }

  CHECK_FALSE(escaped.connected());
  CHECK(observer.expired());
}

TEMPLATE_TEST_CASE(
  "sigslot sig survives a slot that destroys it",
  "[sigslot][sig]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto later_calls = 0;
  auto signal = std::make_unique<policy_sig_t<void(), TestType>>();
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
  auto signal = policy_sig_t<void(), TestType>{};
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
    const auto signal = policy_sig_t<void(), TestType>{};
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
  auto source = policy_sig_t<void(), TestType>{};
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
    auto target = policy_sig_t<void(), TestType>{};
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
      [&signal, &calls] -> void
      {
        for(auto iteration = 0; iteration < iterations; ++iteration)
        {
          const auto connection = signal.connect([&calls] -> void { calls.fetch_add(1, std::memory_order_relaxed); });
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

TEST_CASE("sigslot sig frees disconnected slots when an emission starts", "[sigslot][sig]")
{
  auto signal = arude::sigslot::sig<void(), arude::sigslot::discard, counting_policy>{};
  auto kept_calls = 0;
  const auto kept = signal.connect([&kept_calls] -> void { ++kept_calls; });
  signal.connect([] -> void {}).disconnect();

  // The connection handle is gone and the callable destroyed, but the list
  // still refers to the node until something prunes it.
  const auto before = counters_destroyed;
  CHECK(signal.size() == 1);
  CHECK(counters_destroyed == before);

  // No connect() in between: the emission itself drops the dead slot.
  signal();
  CHECK(counters_destroyed > before);
  CHECK(kept_calls == 1);
  CHECK(kept.connected());
}

TEST_CASE("sigslot sig leaves a list another emission holds as it is", "[sigslot][sig]")
{
  auto signal = arude::sigslot::sig<void(), arude::sigslot::discard, counting_policy>{};
  auto inner_destroyed = std::size_t{0};
  auto disconnect_next = true;
  auto victim = signal.connect([] -> void {});
  const auto outer = signal.connect(
    [&disconnect_next, &victim, &signal, &inner_destroyed] -> void
    {
      if(std::exchange(disconnect_next, false))
      {
        victim.disconnect();
        victim = {};
        const auto before = counters_destroyed;
        signal(); // The outer emission still holds the list, so nothing is freed.
        inner_destroyed = counters_destroyed - before;
      }
    });

  signal();
  CHECK(inner_destroyed == 0);

  const auto before = counters_destroyed;
  signal();
  CHECK(counters_destroyed > before);
  CHECK(outer.connected());
}
