///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The slot node's lifetime rules, exercised directly rather than through a
/// signal, so that a failure here names the node and not whatever sits on it.
///

#include "arude/sigslot/collector.hpp"
#include "arude/sigslot/detail/node_ptr.hpp"
#include "arude/sigslot/detail/result_range.hpp"
#include "arude/sigslot/detail/slot_node.hpp"
#include "arude/sigslot/detail/slot_node_base.hpp"
#include "arude/sigslot/sig.hpp"
#include "arude/sigslot/thread_policy.hpp"
#include "arude/sigslot/void_result.hpp"

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace sigslot_slot_node_test
{

///
/// A user-supplied policy: single_thread's operations under another name, to
/// show that a policy need not be one of the two libarude ships.
///
struct custom_policy final
{
  using counter_t = arude::sigslot::single_thread::counter_t;
  using mutex_t = arude::sigslot::single_thread::mutex_t;

  static auto load(const counter_t& counter) -> std::size_t { return arude::sigslot::single_thread::load(counter); }

  static auto exchange(counter_t& counter, const std::size_t value) -> std::size_t
  {
    return arude::sigslot::single_thread::exchange(counter, value);
  }

  static auto increment(counter_t& counter) -> void { arude::sigslot::single_thread::increment(counter); }

  static auto decrement(counter_t& counter) -> std::size_t { return arude::sigslot::single_thread::decrement(counter); }

  static auto increment_if_nonzero(counter_t& counter) -> bool
  {
    return arude::sigslot::single_thread::increment_if_nonzero(counter);
  }

  static auto decrement_if_nonzero(counter_t& counter) -> bool
  {
    return arude::sigslot::single_thread::decrement_if_nonzero(counter);
  }
};

///
/// A type that is not a policy, lacking every operation.
///
struct not_a_policy final
{
  using counter_t = std::size_t;
  using mutex_t = arude::sigslot::single_thread::mutex_t;
};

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

template<typename Policy, typename Signature>
using node_sptr_t = arude::sigslot::detail::node_ptr<arude::sigslot::detail::slot_node_base<Policy, Signature>>;

template<typename Policy, typename Signature>
using result_t = arude::sigslot::detail::slot_node_base<Policy, Signature>::result_t;

} // namespace sigslot_slot_node_test

using namespace sigslot_slot_node_test; // NOLINT(google-build-using-namespace): test file, not a header.

TEST_CASE("sigslot thread policies satisfy the concept", "[sigslot][thread_policy]")
{
  STATIC_REQUIRE(arude::sigslot::thread_policy_c<arude::sigslot::single_thread>);
  STATIC_REQUIRE(arude::sigslot::thread_policy_c<arude::sigslot::multi_thread>);
  STATIC_REQUIRE(arude::sigslot::thread_policy_c<custom_policy>);
  STATIC_REQUIRE_FALSE(arude::sigslot::thread_policy_c<not_a_policy>);
  STATIC_REQUIRE_FALSE(arude::sigslot::thread_policy_c<int>);
}

TEST_CASE("sigslot default thread policy follows the build", "[sigslot][thread_policy]")
{
#if (defined ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT)
  STATIC_REQUIRE(std::is_same_v<arude::sigslot::default_thread_policy_t, arude::sigslot::single_thread>);
#else
  STATIC_REQUIRE(std::is_same_v<arude::sigslot::default_thread_policy_t, arude::sigslot::multi_thread>);
#endif // #if (defined ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT)
}

TEMPLATE_TEST_CASE(
  "sigslot thread policy counter operations",
  "[sigslot][thread_policy]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread,
  custom_policy)
{
  auto counter = typename TestType::counter_t{0};

  CHECK_FALSE(TestType::increment_if_nonzero(counter));
  CHECK_FALSE(TestType::decrement_if_nonzero(counter));
  CHECK(TestType::load(counter) == 0);

  TestType::increment(counter);
  CHECK(TestType::increment_if_nonzero(counter));
  CHECK(TestType::load(counter) == 2);
  CHECK(TestType::decrement(counter) == 1);
  CHECK(TestType::decrement_if_nonzero(counter));
  CHECK(TestType::load(counter) == 0);
  CHECK(TestType::exchange(counter, 5) == 0);
  CHECK(TestType::load(counter) == 5);
}

TEMPLATE_TEST_CASE(
  "sigslot slot node calls its callable",
  "[sigslot][slot_node]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread,
  custom_policy)
{
  SECTION("Non-void")
  {
    const auto node =
      arude::sigslot::detail::make_slot_node<TestType, int(int)>([](int value) -> int { return value * 2; });
    auto result = result_t<TestType, int(int)>{};
    auto argument = 21;

    CHECK(node->call(result, argument));
    CHECK(result == 42);

    node->disconnect();
  }

  SECTION("Void yields a void_result")
  {
    auto calls = 0;
    const auto node = arude::sigslot::detail::make_slot_node<TestType, void()>([&calls] -> void { ++calls; });
    auto result = result_t<TestType, void()>{};

    CHECK(node->call(result));
    CHECK(result == arude::sigslot::void_result{});
    CHECK(calls == 1);

    node->disconnect();
  }

  SECTION("Arguments arrive as lvalues, so no slot can move them away")
  {
    const auto node = arude::sigslot::detail::make_slot_node<TestType, std::size_t(std::string)>(
      [](std::string text) -> std::size_t
      {
        const auto taken = std::move(text);
        return taken.size();
      });
    auto result = result_t<TestType, std::size_t(std::string)>{};
    auto argument = std::string{"hello"};

    CHECK(node->call(result, argument));
    CHECK(argument == "hello");

    node->disconnect();
  }
}

TEMPLATE_TEST_CASE(
  "sigslot slot node disconnects once",
  "[sigslot][slot_node]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread,
  custom_policy)
{
  auto destroyed = false;
  const auto node = arude::sigslot::detail::make_slot_node<TestType, void()>(
    [probe = destruction_probe{destroyed}] -> void { std::ignore = probe; });
  auto result = result_t<TestType, void()>{};

  CHECK(node->connected());
  CHECK(node->disconnect());
  CHECK_FALSE(node->connected());
  CHECK_FALSE(node->disconnect());

  // The captures go with the disconnect, not with the last reference.
  CHECK(destroyed);
  CHECK_FALSE(node->call(result));
  CHECK_FALSE(result.has_value());
}

TEMPLATE_TEST_CASE(
  "sigslot slot node keeps its callable for a call in progress",
  "[sigslot][slot_node]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread,
  custom_policy)
{
  auto destroyed = false;
  auto captured_during_call = false;
  auto self = node_sptr_t<TestType, void()>{};

  self = arude::sigslot::detail::make_slot_node<TestType, void()>(
    [&self, &destroyed, &captured_during_call, probe = destruction_probe{destroyed}] -> void
    {
      std::ignore = probe;
      CHECK(self->disconnect());
      captured_during_call = !destroyed;
    });

  auto result = result_t<TestType, void()>{};
  CHECK(self->call(result));
  CHECK(captured_during_call);
  CHECK(destroyed);
}

TEMPLATE_TEST_CASE(
  "sigslot slot node releases its pin when the slot throws",
  "[sigslot][slot_node]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread,
  custom_policy)
{
  auto destroyed = false;
  const auto node = arude::sigslot::detail::make_slot_node<TestType, void()>(
    [probe = destruction_probe{destroyed}] -> void
    {
      std::ignore = probe;
      throw std::runtime_error{"slot failed"};
    });
  auto result = result_t<TestType, void()>{};

  CHECK_THROWS_AS(node->call(result), std::runtime_error);
  CHECK(node->connected());

  // Had the pin leaked, the live count would stay above zero and the callable
  // would survive the disconnect.
  CHECK(node->disconnect());
  CHECK(destroyed);
}

TEMPLATE_TEST_CASE(
  "sigslot slot node blocks nest",
  "[sigslot][slot_node]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread,
  custom_policy)
{
  auto calls = 0;
  const auto node = arude::sigslot::detail::make_slot_node<TestType, void()>([&calls] -> void { ++calls; });
  auto result = result_t<TestType, void()>{};

  node->block();
  node->block();
  CHECK(node->blocked());
  CHECK(node->unblock());
  CHECK(node->blocked());
  CHECK_FALSE(node->call(result));
  CHECK(node->unblock());
  CHECK_FALSE(node->blocked());

  // At zero, unblock() does nothing rather than wrapping round.
  CHECK_FALSE(node->unblock());
  CHECK_FALSE(node->blocked());
  CHECK(node->call(result));
  CHECK(calls == 1);

  // A blocked slot is still connected.
  node->block();
  CHECK(node->connected());

  node->disconnect();
}

TEMPLATE_TEST_CASE(
  "sigslot slot node outlives its connection state",
  "[sigslot][slot_node]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread,
  custom_policy)
{
  auto node = arude::sigslot::detail::make_slot_node<TestType, void()>([] -> void {});
  auto copy = node;

  CHECK(copy == node);
  node.reset();
  CHECK(copy->connected());
  CHECK(copy->disconnect());

  // The node is freed with the last reference; ASan and LSan hold that.
  copy.reset();
  CHECK_FALSE(copy);
}

TEMPLATE_TEST_CASE(
  "sigslot slot node tracks objects",
  "[sigslot][slot_node]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread,
  custom_policy)
{
  auto calls = 0;
  auto tracked = std::make_shared<int>(0);
  const auto node = arude::sigslot::detail::make_slot_node<TestType, void()>(
    [&calls] -> void { ++calls; }, std::weak_ptr<int>{tracked});
  auto result = result_t<TestType, void()>{};

  CHECK(node->call(result));
  CHECK(calls == 1);

  tracked.reset();
  result.reset();
  CHECK_FALSE(node->call(result));
  CHECK_FALSE(result.has_value());
  CHECK_FALSE(node->connected());
  CHECK(calls == 1);
}

TEST_CASE("sigslot sig with a policy of one's own", "[sigslot][thread_policy]")
{
  auto signal = arude::sigslot::sig<int(int), arude::sigslot::to_vector, custom_policy>{};
  const auto connection = signal.connect([](int value) -> int { return value * 2; });
  CHECK(signal(4) == std::vector{8});
  CHECK(connection.disconnect());
  CHECK(signal.empty());
}

TEST_CASE("sigslot default-constructed result iterator is at the end", "[sigslot][slot_node]")
{
  using range_t = arude::sigslot::detail::result_range<arude::sigslot::single_thread, void()>;
  const auto iterator = range_t::iterator{};
  CHECK(iterator == std::default_sentinel);
}
