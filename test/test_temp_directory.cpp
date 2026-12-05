///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Tests of test_helpers::temp_directory, which the file tests rely on to keep
/// out of each other's way.
///

#include "test/helpers/temp_directory.hpp"
#include "test/helpers/write_text.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <optional>
#include <string>

SCENARIO("temp_directory gives every instance a new directory of its own", "[test_helpers]")
{
  GIVEN("two temporary directories made from the same name")
  {
    const auto first = test_helpers::temp_directory{"arude_temp_directory_same"};
    const auto second = test_helpers::temp_directory{"arude_temp_directory_same"};

    THEN("they are different directories under the temporary directory")
    {
      REQUIRE(first.path() != second.path());
      REQUIRE(std::filesystem::is_directory(first.path()));
      REQUIRE(std::filesystem::is_directory(second.path()));
      // Compared as directories, not as strings: macOS and Windows hand back
      // the temporary directory with a trailing separator, which
      // parent_path() does not reproduce.
      REQUIRE(std::filesystem::equivalent(first.path().parent_path(), std::filesystem::temp_directory_path()));
      REQUIRE(std::filesystem::equivalent(second.path().parent_path(), std::filesystem::temp_directory_path()));
    }

    THEN("each is named for the test, so a leftover can be traced")
    {
      REQUIRE(first.path().filename().string().starts_with("arude_temp_directory_same_"));
      REQUIRE(second.path().filename().string().starts_with("arude_temp_directory_same_"));
    }

    THEN("each starts empty, and a file is named inside it")
    {
      REQUIRE(std::filesystem::is_empty(first.path()));
      REQUIRE(first.file("a.txt") == first.path() / "a.txt");
      REQUIRE_FALSE(std::filesystem::exists(first.file("a.txt")));
    }
  }
}

SCENARIO("temp_directory removes its directory and nothing else", "[test_helpers]")
{
  GIVEN("a temporary directory holding a file and a subdirectory")
  {
    const auto neighbour = test_helpers::temp_directory{"arude_temp_directory_neighbour"};
    test_helpers::write_text(neighbour.file("kept.txt"), "kept\n");

    // Named after the neighbour, so it is what the old helper, which used the
    // name as given and cleared it first, would have deleted.
    auto directory = std::optional<test_helpers::temp_directory>{};
    directory.emplace(neighbour.path().filename().string());
    const auto path = directory->path();
    std::filesystem::create_directory(directory->file("nested"));
    test_helpers::write_text(directory->file("nested") / "inner.txt", "inner\n");

    REQUIRE(std::filesystem::exists(directory->file("nested") / "inner.txt"));

    WHEN("it goes away")
    {
      directory.reset();

      THEN("its directory and everything in it are gone")
      {
        REQUIRE_FALSE(std::filesystem::exists(path));
      }

      THEN("a directory whose name it shares a prefix with is untouched")
      {
        REQUIRE(std::filesystem::exists(neighbour.file("kept.txt")));
      }
    }
  }
}
