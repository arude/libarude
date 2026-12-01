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
