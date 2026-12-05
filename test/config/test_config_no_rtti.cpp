///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

// Built into the executable without RTTI, beside test_type_key_no_rtti.cpp,
// against a library that was built with it. The section types are reflected
// here, so reflect-cpp's templates are instantiated without RTTI, and a
// document reads, upgrades and writes them in that build.

#include "arude/config.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>

#if (defined __cpp_rtti) || (defined __GXX_RTTI) || (defined _CPP_RTTI)
  #error "test_config_no_rtti.cpp must be built without RTTI; CMakeLists.txt passes -fno-rtti or /GR-."
#endif // #if (defined __cpp_rtti) || (defined __GXX_RTTI) || (defined _CPP_RTTI)

namespace config_no_rtti_test
{

///
/// The first version of a section.
///
struct app_v1
{
  ///
  /// The version this type is stored at.
  ///
  static constexpr auto version = std::uint32_t{1};

  ///
  /// A name.
  ///
  std::string name;
};

///
/// The second version, upgraded from the first.
///
struct app_v2
{
  ///
  /// The version before this one.
  ///
  using previous_t = app_v1;

  ///
  /// The version this type is stored at.
  ///
  static constexpr auto version = std::uint32_t{2};

  ///
  /// \param old The first version.
  /// \return The same section as the second version.
  ///
  static auto upgrade(const app_v1& old) -> app_v2 { return {.name = old.name, .retries = 3}; }

  ///
  /// A name.
  ///
  std::string name;

  ///
  /// How often to retry, new in this version.
  ///
  std::int32_t retries = 0;
};

} // namespace config_no_rtti_test

SCENARIO("a document reads, upgrades and writes a section without RTTI", "[config][document][no_rtti]")
{
  GIVEN("a document holding the section at version 1")
  {
    auto file =
      arude::config::document::parse("[app]\nversion = 1\nname = \"without rtti\"\n", arude::config::file_format::toml);

    WHEN("it is read as version 2")
    {
      const auto app = file.get<config_no_rtti_test::app_v2>("app");

      THEN("it is upgraded")
      {
        REQUIRE(app.name == "without rtti");
        REQUIRE(app.retries == 3);
      }

      THEN("writing it back stores version 2")
      {
        file.set("app", app);

        REQUIRE(file.version("app") == 2);
        REQUIRE(file.to_string().contains("retries = 3"));
      }
    }
  }
}
