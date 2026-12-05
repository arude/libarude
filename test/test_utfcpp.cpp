///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Proves the utfcpp that libarude fetches and links is on a consumer's include
/// path and converts and validates as expected, before anything is built on it.
///

#include <catch2/catch_test_macros.hpp>
#include <utf8/checked.h>
#include <utf8/core.h>
#include <utf8/cpp11.h>
#include <utf8/cpp17.h>

#include <string>
#include <string_view>

// Characters are spelled as escapes rather than typed, so the tests do not
// depend on the encoding a compiler assumes for its source files.

SCENARIO("utfcpp converts UTF-8 to UTF-16 and back without loss", "[utfcpp]")
{
  GIVEN("UTF-8 text with characters one, two, three and four bytes long")
  {
    // U+0061, U+00E9, U+6771 and U+1F3B5, the last outside the BMP.
    const auto text = std::string_view{"a\xC3\xA9\xE6\x9D\xB1\xF0\x9F\x8E\xB5"};

    WHEN("it is converted to UTF-16")
    {
      const auto wide = utf8::utf8to16(text);

      THEN("each character is one code unit, except the last, which is a surrogate pair")
      {
        REQUIRE(wide == u"a\u00E9\u6771\U0001F3B5");
        REQUIRE(wide.size() == 5);
      }

      AND_WHEN("it is converted back to UTF-8")
      {
        const auto narrow = utf8::utf16to8(wide);

        THEN("it is the text it started as")
        {
          REQUIRE(narrow == text);
        }
      }
    }
  }
}

SCENARIO("utfcpp finds and replaces malformed UTF-8", "[utfcpp]")
{
  GIVEN("UTF-8 with a byte that cannot start a character, and a character cut short at the end")
  {
    // Split after each escape, since a hex escape would take the hex digits
    // that follow it as its own.
    const auto text = std::string_view{"ok\xFF"
                                       "end\xE6\x9D"};

    THEN("it is not valid, and the first fault is the stray byte")
    {
      REQUIRE_FALSE(utf8::is_valid(text));
      REQUIRE(utf8::find_invalid(text) == 2);
    }

    THEN("converting it throws rather than guessing")
    {
      REQUIRE_THROWS_AS(utf8::utf8to16(text), utf8::invalid_utf8);
    }

    WHEN("the faults are replaced")
    {
      const auto repaired = utf8::replace_invalid(text);

      THEN("each fault becomes one U+FFFD, and the result is valid")
      {
        REQUIRE(
          repaired == std::string_view{"ok\xEF\xBF\xBD"
                                       "end\xEF\xBF\xBD"});
        REQUIRE(utf8::is_valid(repaired));
      }
    }
  }
}

SCENARIO("utfcpp finds and replaces an unpaired surrogate in UTF-16", "[utfcpp]")
{
  GIVEN("UTF-16 with a high surrogate that no low surrogate follows")
  {
    // Windows allows this in a filename, so a path can hold one.
    static constexpr auto lone_high_surrogate = char16_t{0xD800};
    const auto text = std::u16string{u'a', lone_high_surrogate, u'b'};

    THEN("it is not valid, and converting it to UTF-8 throws")
    {
      REQUIRE_FALSE(utf8::is_valid16(text));
      REQUIRE_THROWS_AS(utf8::utf16to8(text), utf8::invalid_utf16);
    }

    WHEN("the surrogate is replaced")
    {
      const auto repaired = utf8::replace_invalid16(text);

      THEN("it becomes U+FFFD, and the result is valid")
      {
        REQUIRE(repaired == u"a\uFFFDb");
        REQUIRE(utf8::is_valid16(repaired));
      }
    }
  }
}
