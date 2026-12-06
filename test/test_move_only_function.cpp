///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::detail::unique_function, tested directly so that every platform
/// runs it, not only those whose standard library lacks
/// std::move_only_function.
///
#include "arude/detail/move_only_function.hpp"

#include <catch2/catch_test_macros.hpp>

#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>

namespace
{

///
/// \param value A number.
/// \return Twice the number.
///
auto twice(const int value) -> int
{
  return value * 2;
}

} // namespace

SCENARIO("unique_function holds a callable that cannot be copied", "[move_only_function]")
{
  using arude::detail::unique_function;

  static_assert(!std::is_copy_constructible_v<unique_function<void()>>);
  static_assert(std::is_nothrow_move_constructible_v<unique_function<void()>>);
  static_assert(!std::is_constructible_v<unique_function<int()>, std::string (*)()>);
  static_assert(!std::is_constructible_v<unique_function<void()>, unique_function<int()>>);

  GIVEN("a lambda that owns a std::unique_ptr")
  {
    auto owned = std::make_unique<int>(41);
    auto function =
      unique_function<int(int)>{[owned = std::move(owned)](const int step) -> int { return *owned + step; }};

    THEN("it is called with its arguments and returns the result")
    {
      REQUIRE(static_cast<bool>(function));
      REQUIRE(function(1) == 42);
    }

    THEN("moving it moves the callable and leaves the source empty")
    {
      auto moved = std::move(function);
      REQUIRE(moved(2) == 43);
      REQUIRE_FALSE(static_cast<bool>(function)); // NOLINT(bugprone-use-after-move): an empty source is the point.
    }

    THEN("assigning nullptr empties it")
    {
      function = nullptr;
      REQUIRE_FALSE(static_cast<bool>(function));
    }
  }

  GIVEN("nothing, or a null function pointer")
  {
    const auto none = unique_function<void()>{};
    const auto null = unique_function<void()>{nullptr};
    auto* const no_function = static_cast<void (*)()>(nullptr);
    const auto from_null_pointer = unique_function<void()>{no_function};

    THEN("each is empty")
    {
      REQUIRE_FALSE(static_cast<bool>(none));
      REQUIRE_FALSE(static_cast<bool>(null));
      REQUIRE_FALSE(static_cast<bool>(from_null_pointer));
    }
  }

  GIVEN("a function pointer, and a parameter taken by reference")
  {
    auto doubled = unique_function<long(int)>{&twice};
    auto appended = unique_function<void(std::string&)>{[](std::string& text) -> void { text.append("!"); }};

    THEN("the result converts to the declared return type, and the reference reaches the callable")
    {
      REQUIRE(doubled(21) == 42L);
      auto text = std::string{"hi"};
      appended(text);
      REQUIRE(text == "hi!");
    }
  }
}

SCENARIO("move_only_function_t is std::move_only_function where the library has it", "[move_only_function]")
{
#if (defined __cpp_lib_move_only_function)
  STATIC_REQUIRE(std::is_same_v<arude::detail::move_only_function_t<void()>, std::move_only_function<void()>>);
#else
  STATIC_REQUIRE(std::is_same_v<arude::detail::move_only_function_t<void()>, arude::detail::unique_function<void()>>);
#endif // #if (defined __cpp_lib_move_only_function)
}
