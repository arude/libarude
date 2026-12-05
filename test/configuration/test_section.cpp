///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The concepts a section type satisfies: section_c and upgradable_c.
///

#include "arude/config/section.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>

namespace section_test
{
namespace
{

///
/// The smallest section there is.
///
struct plain
{
  static constexpr auto version = std::uint32_t{1};

  int value = 0;
};

///
/// No version at all.
///
struct unversioned
{
  int value = 0;
};

///
/// A version of the wrong type.
///
struct int_version
{
  static constexpr auto version = 1;
};

///
/// A version of a wider type.
///
struct wide_version
{
  static constexpr auto version = std::uint64_t{1};
};

///
/// A version that is not constant.
///
struct mutable_version
{
  // Named as section_c expects, which is the point; mutable on purpose.
  // NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables,readability-identifier-naming)
  static inline auto version = std::uint32_t{1};
};

///
/// A version that is a data member rather than a static one.
///
struct member_version
{
  std::uint32_t version = 1;
};

///
/// Not an aggregate: it has a user-declared constructor.
///
class not_aggregate final
{
public:
  static constexpr auto version = std::uint32_t{1};

  explicit not_aggregate(int value);

private:
  int value_ = 0;
};

///
/// An aggregate that cannot be default constructed.
///
struct not_default_constructible
{
  static constexpr auto version = std::uint32_t{1};

  const int& value; // NOLINT(cppcoreguidelines-avoid-const-or-ref-data-members)
};

///
/// Version 2 of plain, properly upgradable.
///
struct plain_v2
{
  using previous_t = plain;

  static constexpr auto version = std::uint32_t{2};

  static auto upgrade(const plain& old) -> plain_v2 { return {.value = old.value}; }

  int value = 0;
};

///
/// Names a previous version that is not a section.
///
struct previous_not_a_section
{
  using previous_t = unversioned;

  static constexpr auto version = std::uint32_t{2};

  static auto upgrade(const unversioned& old) -> previous_not_a_section { return {.value = old.value}; }

  int value = 0;
};

///
/// Names a previous version that is not older.
///
struct previous_not_older
{
  using previous_t = plain;

  static constexpr auto version = std::uint32_t{1};

  static auto upgrade(const plain& old) -> previous_not_older { return {.value = old.value}; }

  int value = 0;
};

///
/// Its upgrade() returns the wrong type.
///
struct upgrade_returns_other
{
  using previous_t = plain;

  static constexpr auto version = std::uint32_t{2};

  static auto upgrade(const plain& old) -> plain { return old; }
};

///
/// Names a previous version and has no upgrade().
///
struct no_upgrade
{
  using previous_t = plain;

  static constexpr auto version = std::uint32_t{2};
};

///
/// Its upgrade() is not static.
///
struct member_upgrade
{
  using previous_t = plain;

  static constexpr auto version = std::uint32_t{2};

  [[nodiscard]] auto upgrade(const plain& old) const -> member_upgrade { return {.value = old.value + value}; }

  int value = 0;
};

///
/// Its upgrade() takes the previous version by value, which works as well.
///
struct by_value_upgrade
{
  using previous_t = plain;

  static constexpr auto version = std::uint32_t{2};

  static auto upgrade(plain old) -> by_value_upgrade { return {.value = old.value}; }

  int value = 0;
};

///
/// Version 3, upgradable from plain_v2, so a chain of two steps.
///
struct plain_v3
{
  using previous_t = plain_v2;

  static constexpr auto version = std::uint32_t{3};

  static auto upgrade(const plain_v2& old) -> plain_v3 { return {.text = std::to_string(old.value)}; }

  std::string text;
};

} // namespace
} // namespace section_test

TEST_CASE("section_c accepts an aggregate with a constant std::uint32_t version", "[config][section]")
{
  STATIC_REQUIRE(arude::config::section_c<section_test::plain>);
  STATIC_REQUIRE(arude::config::section_c<section_test::plain_v2>);
  STATIC_REQUIRE(arude::config::section_c<section_test::plain_v3>);
}

TEST_CASE("section_c refuses a type without a usable version", "[config][section]")
{
  STATIC_REQUIRE_FALSE(arude::config::section_c<section_test::unversioned>);
  STATIC_REQUIRE_FALSE(arude::config::section_c<section_test::int_version>);
  STATIC_REQUIRE_FALSE(arude::config::section_c<section_test::wide_version>);
  STATIC_REQUIRE_FALSE(arude::config::section_c<section_test::mutable_version>);
  STATIC_REQUIRE_FALSE(arude::config::section_c<section_test::member_version>);
}

TEST_CASE("section_c refuses a type that is not a default constructible aggregate", "[config][section]")
{
  STATIC_REQUIRE_FALSE(arude::config::section_c<section_test::not_aggregate>);
  STATIC_REQUIRE_FALSE(arude::config::section_c<section_test::not_default_constructible>);
  STATIC_REQUIRE_FALSE(arude::config::section_c<int>);
}

TEST_CASE("upgradable_c accepts a section naming an older section and converting from it", "[config][section]")
{
  STATIC_REQUIRE(arude::config::upgradable_c<section_test::plain_v2>);
  STATIC_REQUIRE(arude::config::upgradable_c<section_test::plain_v3>);
  STATIC_REQUIRE(arude::config::upgradable_c<section_test::by_value_upgrade>);
}

TEST_CASE("upgradable_c refuses a malformed upgrade step", "[config][section]")
{
  STATIC_REQUIRE_FALSE(arude::config::upgradable_c<section_test::plain>);
  STATIC_REQUIRE_FALSE(arude::config::upgradable_c<section_test::previous_not_a_section>);
  STATIC_REQUIRE_FALSE(arude::config::upgradable_c<section_test::previous_not_older>);
  STATIC_REQUIRE_FALSE(arude::config::upgradable_c<section_test::upgrade_returns_other>);
  STATIC_REQUIRE_FALSE(arude::config::upgradable_c<section_test::no_upgrade>);
  STATIC_REQUIRE_FALSE(arude::config::upgradable_c<section_test::member_upgrade>);
}
