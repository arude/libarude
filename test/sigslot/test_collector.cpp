///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The collectors, each through a signal, since the range they collect from
/// only exists inside an emission.
///

#include "arude/sigslot/collector.hpp"
#include "arude/sigslot/connection.hpp"
#include "arude/sigslot/sig.hpp"
#include "arude/sigslot/thread_policy.hpp"

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <iterator>
#include <memory>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace
{

///
/// Whether a type is complete, which a sig whose collector is refused is not.
///
template<typename T>
concept complete_c = requires { sizeof(T); };

///
/// A collector of one's own: how many slots ran.
///
struct count final
{
  auto operator()(std::ranges::input_range auto& results) const -> std::size_t
  {
    return static_cast<std::size_t>(std::ranges::distance(results));
  }
};

///
/// A collector of one's own that stops after the first slot.
///
struct first final
{
  template<std::ranges::input_range Range>
  auto operator()(Range& results) const -> std::optional<std::ranges::range_value_t<Range>>
  {
    for(auto& result : results)
    {
      return std::move(result);
    }
    return std::nullopt;
  }
};

///
/// A collector of one's own built from a standard view. std::views::take
/// increments its underlying iterator before it checks its count, so an
/// iterator that called a slot on increment would run one slot too many.
///
struct take_one final
{
  auto operator()(std::ranges::input_range auto& results) const -> std::vector<int>
  {
    return std::ranges::to<std::vector<int>>(results | std::views::take(1));
  }
};

///
/// A collector that throws after the first slot ran.
///
struct throw_after_first final
{
  auto operator()(std::ranges::input_range auto& results) const -> void
  {
    for([[maybe_unused]] const auto& result : results)
    {
      throw std::runtime_error{"collector failed"};
    }
  }
};

///
/// A result whose conversion to bool is not const, so a collector has to test
/// it through the reference the range gives.
///
struct mutable_truth final
{
  bool value = false;

  // NOLINTNEXTLINE(google-explicit-constructor,hicpp-explicit-conversions,readability-make-member-function-const)
  operator bool() { return value; } // Implicit and not const: both are the test.
};

///
/// A result that can be moved but not assigned, which is all a signal asks of
/// one.
///
struct fixed final
{
  const int value; // NOLINT(cppcoreguidelines-avoid-const-or-ref-data-members): unassignable is the point.
};

///
/// A bool signal whose slots return the given values in order and count their
/// calls, so a test can see where a collector stopped.
///
template<typename Collector, typename Policy>
class bool_fixture final
{
public:
  explicit bool_fixture(const std::vector<bool>& answers)
  {
    // A bool, not auto: libc++'s std::vector<bool> yields a proxy referring
    // into answers, which the slot would outlive.
    for(const bool answer : answers)
    {
      connections_.push_back(signal_.connect(
        [this, answer] -> bool
        {
          ++calls_;
          return answer;
        }));
    }
  }

  auto emit() -> bool { return signal_(); }

  [[nodiscard]] auto calls() const -> int { return calls_; }

private:
  int calls_ = 0;
  arude::sigslot::sig<bool(), Collector, Policy> signal_;
  std::vector<arude::sigslot::connection> connections_;
};

} // namespace

TEST_CASE("sigslot collectors refuse a void signal", "[sigslot][collector]")
{
  STATIC_REQUIRE(complete_c<arude::sigslot::sig<void(), arude::sigslot::discard>>);
  STATIC_REQUIRE(complete_c<arude::sigslot::sig<void(), count>>);
  STATIC_REQUIRE_FALSE(complete_c<arude::sigslot::sig<void(), arude::sigslot::to_vector>>);
  STATIC_REQUIRE_FALSE(complete_c<arude::sigslot::sig<void(), arude::sigslot::last>>);
  STATIC_REQUIRE_FALSE(complete_c<arude::sigslot::sig<void(), arude::sigslot::all_of>>);
  STATIC_REQUIRE_FALSE(complete_c<arude::sigslot::sig<void(), arude::sigslot::any_of>>);
  STATIC_REQUIRE_FALSE(complete_c<arude::sigslot::sig<void(), arude::sigslot::and_all>>);
  STATIC_REQUIRE_FALSE(complete_c<arude::sigslot::sig<void(), arude::sigslot::or_all>>);
  STATIC_REQUIRE_FALSE(complete_c<arude::sigslot::sig<void(), arude::sigslot::sum>>);
  STATIC_REQUIRE_FALSE(complete_c<arude::sigslot::sig<std::string(), arude::sigslot::all_of>>);
}

TEMPLATE_TEST_CASE(
  "sigslot collector last", "[sigslot][collector]", arude::sigslot::single_thread, arude::sigslot::multi_thread)
{
  auto signal = arude::sigslot::sig<std::string(), arude::sigslot::last, TestType>{};
  CHECK(signal() == std::nullopt);

  const auto first_slot = signal.connect([] -> std::string { return "first"; });
  const auto second_slot = signal.connect([] -> std::string { return "second"; });
  CHECK(signal() == "second");
}

TEST_CASE("sigslot collectors take a result that cannot be assigned", "[sigslot][collector]")
{
  auto last = arude::sigslot::sig<fixed(), arude::sigslot::last>{};
  auto all = arude::sigslot::sig<fixed()>{};
  const auto first_slot = last.connect([] -> fixed { return {1}; });
  const auto second_slot = last.connect([] -> fixed { return {2}; });
  const auto all_slot = all.connect([] -> fixed { return {3}; });

  const auto result = last();
  CHECK(result.transform([](const fixed& answer) -> int { return answer.value; }) == 2);
  CHECK(all().front().value == 3);
}

TEMPLATE_TEST_CASE(
  "sigslot collector sum", "[sigslot][collector]", arude::sigslot::single_thread, arude::sigslot::multi_thread)
{
  auto signal = arude::sigslot::sig<int(int), arude::sigslot::sum, TestType>{};
  CHECK(signal(1) == 0);

  const auto first_slot = signal.connect([](int value) -> int { return value; });
  const auto second_slot = signal.connect([](int value) -> int { return value * 10; });
  CHECK(signal(2) == 22);
}

TEMPLATE_TEST_CASE(
  "sigslot collector discard calls every slot of a non-void signal",
  "[sigslot][collector]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto calls = 0;
  auto signal = arude::sigslot::sig<int(), arude::sigslot::discard, TestType>{};
  const auto first_slot = signal.connect(
    [&calls] -> int
    {
      ++calls;
      return 1;
    });
  const auto second_slot = signal.connect(
    [&calls] -> int
    {
      ++calls;
      return 2;
    });

  signal();
  CHECK(calls == 2);
}

TEMPLATE_TEST_CASE(
  "sigslot short-circuiting collectors stop early",
  "[sigslot][collector]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  SECTION("all_of")
  {
    auto fixture = bool_fixture<arude::sigslot::all_of, TestType>{
      {true, false, true}
    };
    CHECK_FALSE(fixture.emit());
    CHECK(fixture.calls() == 2);
    CHECK(bool_fixture<arude::sigslot::all_of, TestType>{{}}.emit());
  }

  SECTION("any_of")
  {
    auto fixture = bool_fixture<arude::sigslot::any_of, TestType>{
      {false, true, false}
    };
    CHECK(fixture.emit());
    CHECK(fixture.calls() == 2);
    CHECK_FALSE(bool_fixture<arude::sigslot::any_of, TestType>{{}}.emit());
  }
}

TEMPLATE_TEST_CASE(
  "sigslot call-every-slot collectors do not stop early",
  "[sigslot][collector]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  SECTION("and_all")
  {
    auto fixture = bool_fixture<arude::sigslot::and_all, TestType>{
      {true, false, true}
    };
    CHECK_FALSE(fixture.emit());
    CHECK(fixture.calls() == 3);
    CHECK(
      bool_fixture<arude::sigslot::and_all, TestType>{
        {true, true}
    }
        .emit());
    CHECK(bool_fixture<arude::sigslot::and_all, TestType>{{}}.emit());
  }

  SECTION("or_all")
  {
    auto fixture = bool_fixture<arude::sigslot::or_all, TestType>{
      {false, true, false}
    };
    CHECK(fixture.emit());
    CHECK(fixture.calls() == 3);
    CHECK_FALSE(
      bool_fixture<arude::sigslot::or_all, TestType>{
        {false, false}
    }
        .emit());
    CHECK_FALSE(bool_fixture<arude::sigslot::or_all, TestType>{{}}.emit());
  }
}

TEMPLATE_TEST_CASE(
  "sigslot collector of one's own", "[sigslot][collector]", arude::sigslot::single_thread, arude::sigslot::multi_thread)
{
  SECTION("Counting, on a void signal")
  {
    auto signal = arude::sigslot::sig<void(), count, TestType>{};
    const auto first_slot = signal.connect([] -> void {});
    const auto blocked_slot = signal.connect([] -> void {});
    const auto third_slot = signal.connect([] -> void {});

    blocked_slot.block();
    CHECK(signal() == 2);
  }

  SECTION("Stopping after the first")
  {
    auto calls = 0;
    auto signal = arude::sigslot::sig<int(), first, TestType>{};
    CHECK(signal() == std::nullopt);

    const auto first_slot = signal.connect(
      [&calls] -> int
      {
        ++calls;
        return 1;
      });
    const auto second_slot = signal.connect(
      [&calls] -> int
      {
        ++calls;
        return 2;
      });
    CHECK(signal() == 1);
    CHECK(calls == 1);
  }
}

TEMPLATE_TEST_CASE(
  "sigslot collector built from standard views stops early",
  "[sigslot][collector]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto calls = 0;
  auto signal = arude::sigslot::sig<int(), take_one, TestType>{};
  const auto first_slot = signal.connect(
    [&calls] -> int
    {
      ++calls;
      return 1;
    });
  const auto second_slot = signal.connect(
    [&calls] -> int
    {
      ++calls;
      return 2;
    });

  CHECK(signal() == std::vector{1});
  CHECK(calls == 1);
}

TEMPLATE_TEST_CASE(
  "sigslot boolean collectors test results as static_cast does",
  "[sigslot][collector]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  SECTION("An explicit operator bool")
  {
    auto signal = arude::sigslot::sig<std::unique_ptr<int>(), arude::sigslot::any_of, TestType>{};
    const auto empty_slot = signal.connect([] -> std::unique_ptr<int> { return nullptr; });
    CHECK_FALSE(signal());
    const auto full_slot = signal.connect([] -> std::unique_ptr<int> { return std::make_unique<int>(1); });
    CHECK(signal());
  }

  SECTION("A conversion that is not const")
  {
    auto signal = arude::sigslot::sig<mutable_truth(), arude::sigslot::and_all, TestType>{};
    const auto slot = signal.connect([] -> mutable_truth { return {true}; });
    CHECK(signal());
  }
}

TEMPLATE_TEST_CASE(
  "sigslot collector that throws part way",
  "[sigslot][collector]",
  arude::sigslot::single_thread,
  arude::sigslot::multi_thread)
{
  auto calls = 0;
  auto signal = arude::sigslot::sig<int(), throw_after_first, TestType>{};
  const auto first_slot = signal.connect(
    [&calls] -> int
    {
      ++calls;
      return 1;
    });
  const auto second_slot = signal.connect(
    [&calls] -> int
    {
      ++calls;
      return 2;
    });

  CHECK_THROWS_AS(signal(), std::runtime_error);
  CHECK(calls == 1);
  CHECK(signal.size() == 2);
}
