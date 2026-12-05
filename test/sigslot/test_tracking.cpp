///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Slots tracking objects through std::weak_ptr and std::shared_ptr, and
/// member functions called on a tracked object.
///

#include "arude/sigslot/collector.hpp"
#include "arude/sigslot/connection.hpp"
#include "arude/sigslot/group.hpp"
#include "arude/sigslot/sig.hpp"
#include "arude/sigslot/thread_policy.hpp"

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <tuple>
#include <utility>
#include <vector>

namespace
{

///
/// A receiver with member functions to connect, recording what it was told.
///
class receiver final
{
public:
  auto record(int value) -> void { values.push_back(value); }

  [[nodiscard]] auto doubled(int value) const -> int { return value * factor; }

  auto record_once(arude::sigslot::connection& self, int value) -> void
  {
    values.push_back(value);
    self.disconnect();
  }

  int factor = 2;
  std::vector<int> values;
};

///
/// A base class whose member function is connected on a derived object.
///
class base_receiver
{
public:
  auto record(int value) -> void { values.push_back(value); }

  std::vector<int> values;
};

///
/// The derived object.
///
class derived_receiver final : public base_receiver
{};

///
/// Whether connect() accepts the callable with the options.
///
template<typename F, typename... Options>
concept connectable_c = requires(const arude::sigslot::sig<void(int)>& signal, F callable, Options... options) {
  signal.connect(callable, options...);
};

} // namespace

TEST_CASE("sigslot connect checks a member function against its object", "[sigslot][tracking]")
{
  STATIC_REQUIRE(connectable_c<decltype(&receiver::record), std::shared_ptr<receiver>>);
  STATIC_REQUIRE(connectable_c<decltype(&receiver::record), std::weak_ptr<receiver>>);
  STATIC_REQUIRE(connectable_c<decltype(&receiver::record), arude::sigslot::group, std::shared_ptr<receiver>>);
  STATIC_REQUIRE_FALSE(connectable_c<decltype(&receiver::record)>);
  STATIC_REQUIRE_FALSE(connectable_c<decltype(&receiver::record), std::shared_ptr<int>>);
  STATIC_REQUIRE_FALSE(connectable_c<decltype(&receiver::record), std::shared_ptr<const receiver>>);
  STATIC_REQUIRE_FALSE(connectable_c<decltype(&receiver::record), receiver*>);

  // An array can be tracked, but has no member function to call.
  // NOLINTBEGIN(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays): std::shared_ptr<T[]> is the case.
  STATIC_REQUIRE_FALSE(connectable_c<decltype(&receiver::record), std::shared_ptr<receiver[]>>);
  STATIC_REQUIRE(connectable_c<void (*)(int), std::shared_ptr<receiver[]>>);
  // NOLINTEND(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays)
}

TEMPLATE_TEST_CASE(
  "sigslot tracking an owning pointer that stores null",
  "[sigslot][tracking]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto calls = 0;
  auto signal = arude::sigslot::sig<void(), arude::sigslot::discard, TestType>{};
  auto owner = std::make_shared<int>(1);
  auto alias = std::shared_ptr<void>{owner, nullptr};

  // Pointing at nothing is not expiring: the owner is alive.
  const auto connection = signal.connect([&calls] -> void { ++calls; }, alias);
  signal();
  CHECK(calls == 1);
  CHECK(connection.connected());

  SECTION("A member function on it is skipped, not disconnected")
  {
    const auto null_receiver = std::shared_ptr<receiver>{owner, nullptr};
    auto member_signal = arude::sigslot::sig<void(int), arude::sigslot::discard, TestType>{};
    const auto member = member_signal.connect(&receiver::record, null_receiver);
    member_signal(1);
    CHECK(member.connected());
  }

  // The alias shares the ownership, so both have to go.
  owner.reset();
  alias.reset();
  signal();
  CHECK(calls == 1);
  CHECK_FALSE(connection.connected());
}

TEMPLATE_TEST_CASE(
  "sigslot slot tracking an object", "[sigslot][tracking]", arude::sigslot::single_thread, arude::sigslot::multi_thread)
{
  auto calls = 0;
  auto signal = arude::sigslot::sig<void(), arude::sigslot::discard, TestType>{};
  auto tracked = std::make_shared<int>(0);

  SECTION("Through a std::shared_ptr, which is not kept alive")
  {
    const auto connection = signal.connect([&calls] -> void { ++calls; }, tracked);
    const auto observer = std::weak_ptr<int>{tracked};

    signal();
    tracked.reset();
    CHECK(observer.expired());
    signal();
    CHECK(calls == 1);
    CHECK_FALSE(connection.connected());
    CHECK(signal.empty());
  }

  SECTION("Through a std::weak_ptr, among other options")
  {
    const auto connection =
      signal.connect([&calls] -> void { ++calls; }, arude::sigslot::group{1}, std::weak_ptr<int>{tracked});
    signal();
    tracked.reset();
    signal();
    CHECK(calls == 1);
    CHECK_FALSE(connection.connected());
  }

  SECTION("Any one of several expiring disconnects the slot")
  {
    auto other = std::make_shared<int>(1);
    const auto connection = signal.connect([&calls] -> void { ++calls; }, tracked, other);
    other.reset();
    signal();
    CHECK(calls == 0);
    CHECK_FALSE(connection.connected());
  }
}

TEMPLATE_TEST_CASE(
  "sigslot tracked object lives for the whole call",
  "[sigslot][tracking]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto signal = arude::sigslot::sig<void(), arude::sigslot::discard, TestType>{};
  auto tracked = std::make_shared<int>(7);
  const auto observer = std::weak_ptr<int>{tracked};
  auto alive_after_release = false;

  const auto connection = signal.connect(
    [&tracked, &observer, &alive_after_release] -> void
    {
      tracked.reset();
      alive_after_release = !observer.expired();
    },
    tracked);

  signal();
  CHECK(alive_after_release);
  CHECK(observer.expired());
}

TEMPLATE_TEST_CASE(
  "sigslot tracked object expiring during an emission",
  "[sigslot][tracking]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto later_calls = 0;
  auto signal = arude::sigslot::sig<void(), arude::sigslot::discard, TestType>{};
  auto tracked = std::make_shared<int>(0);
  const auto first = signal.connect([&tracked] -> void { tracked.reset(); });
  const auto later = signal.connect([&later_calls] -> void { ++later_calls; }, tracked);

  signal();
  CHECK(later_calls == 0);
  CHECK_FALSE(later.connected());
}

TEMPLATE_TEST_CASE(
  "sigslot member function slots", "[sigslot][tracking]", arude::sigslot::single_thread, arude::sigslot::multi_thread)
{
  auto object = std::make_shared<receiver>();

  SECTION("Called on the tracked object until it is gone")
  {
    auto signal = arude::sigslot::sig<void(int), arude::sigslot::discard, TestType>{};
    const auto connection = signal.connect(&receiver::record, object);
    signal(1);
    signal(2);
    CHECK(object->values == std::vector{1, 2});

    object.reset();
    signal(3);
    CHECK_FALSE(connection.connected());
  }

  SECTION("A const member function, through a std::weak_ptr to const")
  {
    auto signal = arude::sigslot::sig<int(int), arude::sigslot::to_vector, TestType>{};
    const auto connection = signal.connect(&receiver::doubled, std::weak_ptr<const receiver>{object});
    CHECK(signal(21) == std::vector{42});
  }

  SECTION("Extended")
  {
    auto signal = arude::sigslot::sig<void(int), arude::sigslot::discard, TestType>{};
    const auto connection = signal.connect_extended(&receiver::record_once, object);
    signal(1);
    signal(2);
    CHECK(object->values == std::vector{1});
    CHECK_FALSE(connection.connected());
  }
}

TEMPLATE_TEST_CASE(
  "sigslot tracking edge cases", "[sigslot][tracking]", arude::sigslot::single_thread, arude::sigslot::multi_thread)
{
  auto calls = 0;
  auto signal = arude::sigslot::sig<void(int), arude::sigslot::discard, TestType>{};

  SECTION("An object already gone when connecting")
  {
    const auto connection = signal.connect([&calls](int) -> void { ++calls; }, std::weak_ptr<int>{});
    CHECK(connection.connected());
    signal(1);
    CHECK(calls == 0);
    CHECK_FALSE(connection.connected());
  }

  SECTION("A base-class member function on a derived object")
  {
    const auto object = std::make_shared<derived_receiver>();
    const auto connection = signal.connect(&base_receiver::record, object);
    signal(4);
    CHECK(object->values == std::vector{4});
  }

  SECTION("A member function with a second tracked object that goes first")
  {
    const auto object = std::make_shared<receiver>();
    auto other = std::make_shared<int>(0);
    const auto connection = signal.connect(&receiver::record, object, other);
    other.reset();
    signal(1);
    CHECK(object->values.empty());
    CHECK_FALSE(connection.connected());
  }

  SECTION("Expiry releases the slot's captures")
  {
    auto tracked = std::make_shared<int>(0);
    auto captured = std::make_shared<int>(0);
    const auto observer = std::weak_ptr<int>{captured};
    const auto connection =
      signal.connect([captured = std::move(captured)](int) -> void { std::ignore = captured; }, tracked);
    tracked.reset();
    signal(1);
    CHECK(observer.expired());
  }
}
