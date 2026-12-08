///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::script::quota_backend.
///

#include "arude/script/folder_backend.hpp"
#include "arude/script/quota_backend.hpp"
#include "arude/script/script_error.hpp"
#include "arude/script/vfs_backend.hpp"
#include "test/helpers/temp_directory.hpp"
#include "test/helpers/write_text.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace
{

using arude::script::folder_access;
using arude::script::folder_backend;
using arude::script::quota_backend;
using arude::script::script_error;
using arude::script::write_mode;

} // namespace

SCENARIO("A quota backend keeps the files it holds within a limit", "[script][vfs]")
{
  GIVEN("a writable folder with ten bytes in it already, held to a quota of 32")
  {
    const auto folder = test_helpers::temp_directory{"quota"};
    std::filesystem::create_directories(folder.path() / "old" / "deeper");
    test_helpers::write_text(folder.path() / "old" / "deeper" / "ten.txt", "0123456789");
    const auto quota = quota_backend{std::make_shared<folder_backend>(folder.path(), folder_access::read_write), 32};

    THEN("what is there is counted, and writes are counted as they happen")
    {
      REQUIRE(quota.quota() == 32);
      REQUIRE(quota.is_writable());
      REQUIRE(quota.used().value() == 10);
      REQUIRE(quota.write("a.txt", "12345678", write_mode::replace).has_value());
      REQUIRE(quota.used().value() == 18);
      REQUIRE(quota.write("a.txt", "1234", write_mode::append).has_value());
      REQUIRE(quota.used().value() == 22);
      REQUIRE(quota.write("a.txt", "1", write_mode::replace).has_value());
      REQUIRE(quota.used().value() == 11);
      REQUIRE(quota.read("a.txt").value() == "1");
      REQUIRE(quota.list("").value().size() == 2);
      REQUIRE(quota.info("a.txt").value().size == 1);
      REQUIRE(quota.native_path("a.txt") == folder.path() / "a.txt");
    }

    THEN("a write that would go past the quota is refused whole")
    {
      REQUIRE(quota.write("a.txt", std::string(22, 'x'), write_mode::replace).has_value());
      REQUIRE(quota.write("a.txt", "x", write_mode::append).error() == script_error::over_quota);
      REQUIRE(quota.write("b.txt", "x", write_mode::replace).error() == script_error::over_quota);
      REQUIRE(quota.read("a.txt").value().size() == 22);
      REQUIRE_FALSE(quota.info("b.txt").has_value());
      REQUIRE(quota.used().value() == 32);
    }

    THEN("removing files makes room again")
    {
      REQUIRE(quota.write("a.txt", std::string(22, 'x'), write_mode::replace).has_value());
      REQUIRE(quota.remove("old/deeper/ten.txt").has_value());
      REQUIRE(quota.used().value() == 22);
      REQUIRE(quota.remove("old/deeper").has_value());
      REQUIRE(quota.remove("missing.txt").error() == script_error::not_found);
      REQUIRE(quota.write("b.txt", std::string(10, 'y'), write_mode::replace).has_value());
      REQUIRE(quota.used().value() == 32);
    }

    THEN("a failed write is counted again rather than guessed at")
    {
      REQUIRE(quota.write("old", "x", write_mode::replace).error() == script_error::invalid_path);
      REQUIRE(quota.used().value() == 10);
    }
  }

  GIVEN("a quota already exceeded by what was there before")
  {
    const auto folder = test_helpers::temp_directory{"quota_over"};
    test_helpers::write_text(folder.path() / "big.txt", "0123456789");
    const auto quota = quota_backend{std::make_shared<folder_backend>(folder.path(), folder_access::read_write), 4};

    THEN("a write that shrinks a file is still allowed, and one that grows it is not")
    {
      REQUIRE(quota.write("big.txt", "x", write_mode::append).error() == script_error::over_quota);
      REQUIRE(quota.write("big.txt", "01234567", write_mode::replace).has_value());
      REQUIRE(quota.used().value() == 8);
    }
  }

  GIVEN("a quota over a folder that does not exist yet, and one over a read-only folder")
  {
    const auto folder = test_helpers::temp_directory{"quota_new"};
    const auto fresh =
      quota_backend{std::make_shared<folder_backend>(folder.path() / "new", folder_access::read_write), 4};
    const auto read_only = quota_backend{std::make_shared<folder_backend>(folder.path()), 4};

    THEN("the first holds nothing until written, and the second refuses writes")
    {
      REQUIRE(fresh.used().value() == std::uint64_t{0});
      REQUIRE(fresh.write("a/b.txt", "1234", write_mode::replace).has_value());
      REQUIRE(fresh.used().value() == 4);
      REQUIRE_FALSE(read_only.is_writable());
      REQUIRE(read_only.write("a.txt", "x", write_mode::replace).error() == script_error::read_only);
    }
  }
}
