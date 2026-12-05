///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "arude/enum.hpp"

#include "arude/exception.hpp"

#include <catch2/catch_test_macros.hpp>
#include <magic_enum/magic_enum.hpp>
#include <magic_enum/magic_enum_bitwise.hpp>

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <string_view>
#include <tuple>

namespace enum_test
{

///
/// Contiguous from zero, which is the ordinary case.
///
// The default int base is the point: it is what most enumerations have, and the
// contrast with status below is what makes the promotion test mean anything.
// NOLINTNEXTLINE(performance-enum-size)
enum class colour
{
  red,
  green,
  blue
};

///
/// A character-like underlying type, so the failure message is checked against
/// the promotion that keeps it printing a number rather than a glyph.
///
enum class status : unsigned char
{
  ok = 1,
  failed = 2
};

///
/// Formatted by a specialization of its own, which has to win over the
/// formatter arude/enum.hpp brings in for every enumeration.
///
enum class shade : std::uint8_t
{
  light,
  dark
};

///
/// Single-bit values, combined through arude::bitwise_operators.
///
enum class access : std::uint8_t
{
  read = 1U << 0U,
  write = 1U << 1U,
  execute = 1U << 2U
};

///
/// Has operator| and operator& found by ADL, and names a value of two bits.
/// magic_enum would take it for flags and reject that value, unless detection
/// is off.
///
enum class permission : std::uint8_t
{
  none = 0,
  read = 1U << 0U,
  write = 1U << 1U,
  all = read | write
};

MAGIC_ENUM_DEFINE_BITWISE_OPERATORS(permission);

///
/// A set of flags that says so, through is_flags below.
///
enum class option : std::uint8_t
{
  none = 0,
  verbose = 1U << 0U,
  quiet = 1U << 1U
};

///
/// Names a value one past the default reflection range, which magic_enum's
/// range check would refuse to compile.
///
enum class level : std::uint8_t
{
  low = 1,
  high = 0x80
};

///
/// Whether enum_cast_throw takes an argument of type T for colour.
/// \tparam T Argument type to try.
///
template<typename T>
concept castable_from_c = requires(T value) { arude::enum_cast_throw<colour>(value); };

} // namespace enum_test

template<>
struct magic_enum::customize::enum_range<enum_test::option>
{
  static constexpr bool is_flags = true;
};

template<>
struct std::formatter<enum_test::shade> : formatter<string_view>
{
  auto format(const enum_test::shade& val, auto& ctx) const -> decltype(ctx.out())
  {
    return formatter<string_view>::format(val == enum_test::shade::light ? "pale" : "deep", ctx);
  }
};

SCENARIO("enum_c admits enumerations and nothing else", "[enum]")
{
  GIVEN("the concept")
  {
    THEN("an enumeration satisfies it")
    {
      STATIC_REQUIRE(arude::enum_c<enum_test::colour>);
      STATIC_REQUIRE(arude::enum_c<enum_test::status>);
    }

    THEN("a non-enumeration does not")
    {
      STATIC_REQUIRE(!arude::enum_c<int>);
      STATIC_REQUIRE(!arude::enum_c<std::string_view>);
    }
  }
}

SCENARIO("enum_cast_throw converts an underlying integer", "[enum]")
{
  using enum_test::colour;

  GIVEN("an integer matching an enumerator")
  {
    THEN("the enumerator comes back, and does so at compile time")
    {
      STATIC_REQUIRE(arude::enum_cast_throw<colour>(0) == colour::red);
      STATIC_REQUIRE(arude::enum_cast_throw<colour>(2) == colour::blue);
    }

    // STATIC_REQUIRE is a static_assert: it proves the conversion at compile
    // time and emits no code, so the returning branch stays unexecuted and
    // coverage reports it as a gap. Calling it here is what closes that, and
    // the argument goes through a variable so the call cannot be folded away.
    THEN("the enumerator comes back at run time too")
    {
      const auto value = 1;

      REQUIRE(arude::enum_cast_throw<colour>(value) == colour::green);
    }
  }

  GIVEN("an integer matching no enumerator")
  {
    THEN("it throws rather than returning an empty optional")
    {
      REQUIRE_THROWS_AS(arude::enum_cast_throw<colour>(99), arude::exception_base);
    }

    THEN("the message names the type and the value")
    {
      try
      {
        std::ignore = arude::enum_cast_throw<colour>(99);
        FAIL("enum_cast_throw returned instead of throwing");
      }
      catch(const arude::exception_base& ex)
      {
        REQUIRE(ex.str().contains("colour"));
        REQUIRE(ex.str().contains("99"));
      }
    }
  }

  // The underlying type is unsigned char, so an unpromoted value would format
  // as whichever character has that code rather than as the number.
  GIVEN("an enumeration with a character-like underlying type")
  {
    // A second instantiation of the same template, so its returning branch is
    // counted separately from colour's and needs its own run-time call.
    THEN("a valid value converts at run time")
    {
      const auto value = static_cast<unsigned char>(1);

      REQUIRE(arude::enum_cast_throw<enum_test::status>(value) == enum_test::status::ok);
    }

    THEN("the message still reports the value as a number")
    {
      try
      {
        std::ignore = arude::enum_cast_throw<enum_test::status>(65);
        FAIL("enum_cast_throw returned instead of throwing");
      }
      catch(const arude::exception_base& ex)
      {
        REQUIRE(ex.str().contains("65"));
        REQUIRE(!ex.str().contains('A'));
      }
    }
  }
}

// The parameter used to be the underlying type, so a wider argument narrowed
// at the call and 257 came back as whatever enumerator 1 is.
SCENARIO("enum_cast_throw checks an integer before narrowing it", "[enum]")
{
  using enum_test::status;

  GIVEN("an integer that does not fit the underlying type")
  {
    THEN("it throws rather than wrapping onto an enumerator")
    {
      const auto wraps_to_ok = 257;
      const auto wraps_to_255 = -1;

      REQUIRE_THROWS_AS(arude::enum_cast_throw<status>(wraps_to_ok), arude::exception_base);
      REQUIRE_THROWS_AS(arude::enum_cast_throw<status>(wraps_to_255), arude::exception_base);
    }

    THEN("the message reports the value as passed")
    {
      try
      {
        std::ignore = arude::enum_cast_throw<status>(257);
        FAIL("enum_cast_throw returned instead of throwing");
      }
      catch(const arude::exception_base& ex)
      {
        REQUIRE(ex.str().contains("257"));
      }
    }
  }

  GIVEN("an integer of a wider type that does fit")
  {
    THEN("it converts like any other")
    {
      STATIC_REQUIRE(arude::enum_cast_throw<status>(2LL) == status::failed);
      STATIC_REQUIRE(arude::enum_cast_throw<status>(std::size_t{1}) == status::ok);
    }
  }

  GIVEN("the argument types")
  {
    THEN("every integral type is taken but bool")
    {
      STATIC_REQUIRE(enum_test::castable_from_c<long long>);
      STATIC_REQUIRE(enum_test::castable_from_c<unsigned char>);
      STATIC_REQUIRE(!enum_test::castable_from_c<bool>);
      STATIC_REQUIRE(!enum_test::castable_from_c<double>);
    }
  }
}

SCENARIO("enum_cast_throw converts a name", "[enum]")
{
  using enum_test::colour;

  GIVEN("a name matching an enumerator")
  {
    THEN("the enumerator comes back")
    {
      REQUIRE(arude::enum_cast_throw<colour>("green") == colour::green);
    }
  }

  GIVEN("a name differing only in case")
  {
    THEN("the exact-match default rejects it")
    {
      REQUIRE_THROWS_AS(arude::enum_cast_throw<colour>("GREEN"), arude::exception_base);
    }

    THEN("case_insensitive accepts it, so the predicate reaches enum_cast")
    {
      REQUIRE(arude::enum_cast_throw<colour>("GREEN", arude::case_insensitive) == colour::green);
    }

    // Passing the predicate instantiates the template a second time, and that
    // instantiation only ever succeeded above, leaving its throwing branch
    // unexecuted. A name that matches under no comparison reaches it.
    THEN("case_insensitive still throws on a name that matches nothing")
    {
      REQUIRE_THROWS_AS(arude::enum_cast_throw<colour>("puce", arude::case_insensitive), arude::exception_base);
    }
  }

  GIVEN("a name matching no enumerator")
  {
    THEN("the message names the type and the name")
    {
      try
      {
        std::ignore = arude::enum_cast_throw<colour>("puce");
        FAIL("enum_cast_throw returned instead of throwing");
      }
      catch(const arude::exception_base& ex)
      {
        REQUIRE(ex.str().contains("colour"));
        REQUIRE(ex.str().contains("puce"));
      }
    }
  }
}

// The whole reason enum_cast_throw takes a source_location: an exception
// reporting enum.hpp as the throw site would say nothing about which call
// failed. This also pins the exception<void> spelling in the definition, since
// deducing the payload instead would leave the location defaulted to enum.hpp.
SCENARIO("enum_cast_throw reports the caller's location", "[enum]")
{
  GIVEN("a failing conversion")
  {
    THEN("the exception points at this file, not at enum.hpp")
    {
      try
      {
        std::ignore = arude::enum_cast_throw<enum_test::colour>(99);
        FAIL("enum_cast_throw returned instead of throwing");
      }
      catch(const arude::exception_base& ex)
      {
        REQUIRE(std::string_view{ex.where().file_name()}.contains("test_enum.cpp"));
      }
    }
  }
}

SCENARIO("including arude/enum.hpp makes every enumeration formattable", "[enum]")
{
  GIVEN("an enumeration with no formatter of its own")
  {
    THEN("a declared value formats as its name")
    {
      REQUIRE(std::format("{}", enum_test::colour::green) == "green");
    }

    THEN("a value that names no enumerator formats as its integer")
    {
      REQUIRE(std::format("{}", static_cast<enum_test::colour>(42)) == "42");
    }
  }

  // What arude/enum.hpp tells a type that wants something else to do, so it
  // has to keep working whatever magic_enum's formatter turns into.
  GIVEN("an enumeration with a full std::formatter specialization")
  {
    THEN("the specialization takes precedence over the blanket formatter")
    {
      REQUIRE(std::format("{}", enum_test::shade::light) == "pale");
      REQUIRE(std::format("{}", enum_test::shade::dark) == "deep");
    }
  }
}

SCENARIO("bitwise_operators combine flag enumerations", "[enum]")
{
  using enum_test::access;

  // The operators are opt-in, so this using-directive is what a caller writes,
  // at block scope, to combine flags.
  using namespace arude::bitwise_operators; // NOLINT(google-build-using-namespace): block scope, as enum.hpp asks.

  GIVEN("the binary operators")
  {
    THEN("they combine, mask and toggle, at compile time")
    {
      STATIC_REQUIRE(arude::enum_integer(access::read | access::write) == 3U);
      STATIC_REQUIRE(((access::read | access::write) & access::write) == access::write);
      STATIC_REQUIRE(arude::enum_integer(access::read ^ access::read) == 0U);
    }

    THEN("complement keeps every bit but the one complemented")
    {
      STATIC_REQUIRE((~access::read & access::write) == access::write);
      STATIC_REQUIRE(arude::enum_integer(~access::read & access::read) == 0U);
    }
  }

  GIVEN("the compound assignments")
  {
    THEN("each updates its left operand in place")
    {
      auto flags = access::read;

      flags |= access::execute;
      REQUIRE(flags == (access::read | access::execute));

      flags &= access::execute;
      REQUIRE(flags == access::execute);

      flags ^= access::write;
      REQUIRE(flags == (access::write | access::execute));
    }
  }
}

SCENARIO("flags are opt-in", "[enum]")
{
  using enum_test::permission;

  // That this compiles at all is half the test: with detection on, the
  // two-bit all is a static_assert failure inside magic_enum.
  GIVEN("an enumeration with ADL bitwise operators and no is_flags")
  {
    THEN("it reflects as an ordinary enumeration, multi-bit value included")
    {
      STATIC_REQUIRE(arude::enum_count<permission>() == 4);
      STATIC_REQUIRE(arude::enum_name(permission::all) == "all");
    }

    THEN("a combination it does not name formats as its integer")
    {
      REQUIRE(std::format("{}", permission::read | permission::none) == "read");
      REQUIRE(std::format("{}", static_cast<permission>(4U)) == "4");
    }
  }

  // The case that decided it: a standard type with operators of its own and a
  // two-bit general, which every arude header makes formattable.
  GIVEN("std::chars_format")
  {
    THEN("it still formats, by name")
    {
      REQUIRE(std::format("{}", std::chars_format::general) == "general");
    }
  }

  GIVEN("an enumeration that declares is_flags")
  {
    using enum_test::option;
    using namespace arude::bitwise_operators; // NOLINT(google-build-using-namespace): block scope, as enum.hpp asks.

    THEN("it reflects its named bits and formats a combination by name")
    {
      STATIC_REQUIRE(arude::enum_count<option>() == 3);
      REQUIRE(std::format("{}", option::verbose | option::quiet) == "verbose|quiet");
    }
  }
}

// That these compile is the test: with the range check on, each is a
// static_assert failure inside magic_enum.
SCENARIO("an enumerator outside the reflection range formats as its integer", "[enum]")
{
  GIVEN("an enumeration naming a value just past the range")
  {
    THEN("the value inside the range formats by name, the one outside by number")
    {
      REQUIRE(std::format("{}", enum_test::level::low) == "low");
      REQUIRE(std::format("{}", enum_test::level::high) == "128");
    }
  }

  // owner_write is 0200 by the standard, one past the default range.
  GIVEN("std::filesystem::perms")
  {
    THEN("it still formats")
    {
      REQUIRE(std::format("{}", std::filesystem::perms::others_exec) == "others_exec");
      REQUIRE(std::format("{}", std::filesystem::perms::owner_write) == "128");
    }
  }
}
