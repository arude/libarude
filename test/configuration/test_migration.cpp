///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Tests of versioned configurations and their migration, with the versions
/// and version-key edge cases they need defined here.
///

#include "arude/config/binary.hpp"
#include "arude/config/migration.hpp"
#include "test/helpers/config_test_v1.hpp"
#include "test/helpers/config_test_v2.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <type_traits>

namespace
{
namespace migration_test
{

///
/// A version 1 configuration with nothing left at its default.
/// Built by a function so the compile-time tests below can have one too.
///
/// \return The configuration.
///
[[nodiscard]] constexpr auto make_v1() -> test_helpers::config_test_v1
{
  static constexpr auto secret = std::array{std::byte{0x01}, std::byte{0x02}, std::byte{0x03}};

  return test_helpers::config_test_v1{.name = "example", .retries = 7, .secret = arude::config::binary{secret}};
}

///
/// The first of two versions linked by previous_t alone.
/// No upgrade() is declared for it, so the version after it has nothing to
/// disagree with.
///
struct unlinked_v1
{
  ///
  /// \see test_helpers::config_test_v1::config_version
  ///
  static constexpr auto config_version = arude::config::version_t{1};
};

///
/// The second of two versions linked by previous_t alone.
///
struct unlinked_v2
{
  ///
  /// \see test_helpers::config_test_v2::previous_t
  ///
  using previous_t = unlinked_v1;

  ///
  /// \see test_helpers::config_test_v1::config_version
  ///
  static constexpr auto config_version = arude::config::version_t{2};
};

///
/// A configuration that still declares a version data member, which would
/// collide with the version key arude::config writes itself.
///
struct with_version_member
{
  ///
  /// \see test_helpers::config_test_v1::config_version
  ///
  static constexpr auto config_version = arude::config::version_t{1};

  ///
  /// The member configuration_c refuses.
  ///
  arude::config::version_t version = config_version;
};

///
/// A configuration with a static member called version, which reflect-cpp
/// does not write and so collides with nothing.
///
struct with_static_version
{
  ///
  /// \see test_helpers::config_test_v1::config_version
  ///
  static constexpr auto config_version = arude::config::version_t{1};

  ///
  /// Not a data member of an object, so not written.
  ///
  static constexpr auto version = 7;
};

} // namespace migration_test

} // namespace

SCENARIO("a configuration states its version", "[config][migration]")
{
  GIVEN("the example configuration's versions")
  {
    THEN("each satisfies the concept and names its own number")
    {
      STATIC_REQUIRE(arude::config::configuration_c<test_helpers::config_test_v1>);
      STATIC_REQUIRE(arude::config::configuration_c<test_helpers::config_test_v2>);
      STATIC_REQUIRE(arude::config::version_of<test_helpers::config_test_v1>() == 1);
      STATIC_REQUIRE(arude::config::version_of<test_helpers::config_test_v2>() == 2);
    }

    THEN("neither declares a member for the version key, which is arude::config's")
    {
      STATIC_REQUIRE(!arude::config::detail::declares_version_member_c<test_helpers::config_test_v1>);
      STATIC_REQUIRE(!arude::config::detail::declares_version_member_c<test_helpers::config_test_v2>);
    }

    THEN("the current alias is the newest of them")
    {
      STATIC_REQUIRE(std::is_same_v<test_helpers::config_test_t, test_helpers::config_test_v2>);
    }
  }

  GIVEN("a type that is not a configuration at all")
  {
    THEN("the concept says so")
    {
      STATIC_REQUIRE(!arude::config::configuration_c<int>);
      STATIC_REQUIRE(!arude::config::configuration_c<arude::config::binary>);
    }
  }
}

SCENARIO("a configuration cannot declare a member called version", "[config][migration]")
{
  GIVEN("a type that declares a version data member beside config_version")
  {
    THEN("it is not a configuration, as the member would collide with the version key")
    {
      STATIC_REQUIRE(arude::config::detail::declares_version_member_c<migration_test::with_version_member>);
      STATIC_REQUIRE(!arude::config::configuration_c<migration_test::with_version_member>);
    }
  }

  GIVEN("a type whose only version besides config_version is a static member")
  {
    THEN("it is a configuration, as nothing of that name is written")
    {
      STATIC_REQUIRE(!arude::config::detail::declares_version_member_c<migration_test::with_static_version>);
      STATIC_REQUIRE(arude::config::configuration_c<migration_test::with_static_version>);
    }
  }
}

SCENARIO("the versions are linked in both directions", "[config][migration]")
{
  GIVEN("version 2, which was released after version 1")
  {
    THEN("it names version 1 as the one before it")
    {
      STATIC_REQUIRE(arude::config::has_previous_configuration_c<test_helpers::config_test_v2>);
      STATIC_REQUIRE(std::is_same_v<test_helpers::config_test_v2::previous_t, test_helpers::config_test_v1>);
    }

    THEN("version 1 names nothing before it, which is what ends the chain")
    {
      STATIC_REQUIRE(!arude::config::has_previous_configuration_c<test_helpers::config_test_v1>);
    }

    THEN("the steps between the two exist")
    {
      STATIC_REQUIRE(arude::config::upgradable_configuration_c<test_helpers::config_test_v1>);
      STATIC_REQUIRE(arude::config::downgradable_configuration_c<test_helpers::config_test_v2>);
    }

    THEN("the ends of the chain have no step past them")
    {
      STATIC_REQUIRE(!arude::config::downgradable_configuration_c<test_helpers::config_test_v1>);
      STATIC_REQUIRE(!arude::config::upgradable_configuration_c<test_helpers::config_test_v2>);
    }
  }
}

SCENARIO("previous_t and upgrade() describe each step alike", "[config][migration]")
{
  GIVEN("version 2, which names version 1 as previous_t")
  {
    THEN("version 1's upgrade() returns version 2, so the two links agree")
    {
      STATIC_REQUIRE(
        std::is_same_v<decltype(test_helpers::upgrade(test_helpers::config_test_v1{})), test_helpers::config_test_v2>);
      STATIC_REQUIRE(arude::config::detail::upgrade_matches_previous<test_helpers::config_test_v2>());
    }
  }

  GIVEN("version 1, which names no previous_t")
  {
    THEN("there is nothing for an upgrade() to disagree with")
    {
      STATIC_REQUIRE(arude::config::detail::upgrade_matches_previous<test_helpers::config_test_v1>());
    }
  }

  GIVEN("a version whose previous_t declares no upgrade()")
  {
    THEN("there is nothing for an upgrade() to disagree with either")
    {
      STATIC_REQUIRE(arude::config::has_previous_configuration_c<migration_test::unlinked_v2>);
      STATIC_REQUIRE(!arude::config::upgradable_configuration_c<migration_test::unlinked_v1>);
      STATIC_REQUIRE(arude::config::detail::upgrade_matches_previous<migration_test::unlinked_v2>());
    }
  }

  GIVEN("version 1, whose upgrade() returns version 2")
  {
    THEN("version 2 names version 1 as previous_t, so the two links agree")
    {
      STATIC_REQUIRE(std::is_same_v<test_helpers::config_test_v2::previous_t, test_helpers::config_test_v1>);
      STATIC_REQUIRE(arude::config::detail::upgrade_matches_next<test_helpers::config_test_v1>());
    }
  }

  GIVEN("version 2, which declares no upgrade()")
  {
    THEN("there is no step forwards to disagree with previous_t")
    {
      STATIC_REQUIRE(arude::config::detail::upgrade_matches_next<test_helpers::config_test_v2>());
    }
  }

  GIVEN("a version that declares no upgrade() although a later version names it as previous_t")
  {
    THEN("there is no step forwards to disagree with previous_t either")
    {
      STATIC_REQUIRE(arude::config::detail::upgrade_matches_next<migration_test::unlinked_v1>());
    }
  }
}

SCENARIO("upgrade carries a configuration forward", "[config][migration]")
{
  GIVEN("a version 1 configuration")
  {
    const auto val = migration_test::make_v1();

    WHEN("it is upgraded")
    {
      const auto upgraded = test_helpers::upgrade(val);

      THEN("what version 2 kept comes across unchanged")
      {
        REQUIRE(upgraded.name == val.name);
        REQUIRE(upgraded.retries == val.retries);
        REQUIRE(upgraded.secret == val.secret);
      }

      THEN("what version 2 added takes its default")
      {
        REQUIRE(upgraded.endpoint == "localhost");
      }

      THEN("the version follows the type rather than the value it came from")
      {
        STATIC_REQUIRE(arude::config::version_of<std::remove_cvref_t<decltype(upgraded)>>() == 2);
      }
    }
  }
}

SCENARIO("downgrade drops what the older version cannot hold", "[config][migration]")
{
  GIVEN("a version 2 configuration with an endpoint")
  {
    auto val = test_helpers::upgrade(migration_test::make_v1());
    val.endpoint = "example.invalid";

    WHEN("it is downgraded and upgraded again")
    {
      const auto round_trip = test_helpers::upgrade(test_helpers::downgrade(val));

      THEN("everything version 1 can hold survives")
      {
        REQUIRE(round_trip.name == val.name);
        REQUIRE(round_trip.retries == val.retries);
        REQUIRE(round_trip.secret == val.secret);
      }

      THEN("the endpoint does not, which is what makes the step lossy")
      {
        REQUIRE(round_trip.endpoint == "localhost");
      }
    }
  }
}

SCENARIO("migrate walks the chain in either direction", "[config][migration]")
{
  GIVEN("a version 1 configuration")
  {
    const auto val = migration_test::make_v1();

    WHEN("it is migrated to the current version")
    {
      const auto migrated = arude::config::migrate<test_helpers::config_test_t>(val);

      THEN("it arrives as version 2, carrying what it had")
      {
        STATIC_REQUIRE(std::is_same_v<decltype(migrated), const test_helpers::config_test_v2>);
        REQUIRE(migrated.name == val.name);
      }
    }

    WHEN("it is migrated to its own version")
    {
      const auto migrated = arude::config::migrate<test_helpers::config_test_v1>(val);

      THEN("it is copied rather than sent through a step")
      {
        REQUIRE(migrated.name == val.name);
      }
    }
  }

  GIVEN("a version 2 configuration")
  {
    const auto val = test_helpers::upgrade(migration_test::make_v1());

    WHEN("it is migrated back to version 1")
    {
      const auto migrated = arude::config::migrate<test_helpers::config_test_v1>(val);

      THEN("it arrives as version 1")
      {
        STATIC_REQUIRE(std::is_same_v<decltype(migrated), const test_helpers::config_test_v1>);
        REQUIRE(migrated.retries == val.retries);
      }
    }
  }

  GIVEN("a constant expression context")
  {
    THEN("a migration is one too, because every step is")
    {
      STATIC_REQUIRE(arude::config::migrate<test_helpers::config_test_v2>(migration_test::make_v1()).retries == 7);
      STATIC_REQUIRE(
        arude::config::migrate<test_helpers::config_test_v2>(migration_test::make_v1()).endpoint == "localhost");
    }
  }
}
