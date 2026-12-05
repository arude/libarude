///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::fs::scan(), diff() and list_existing(), and the scan_pass behind
/// them: what a scan records, what it leaves out, and how two scans compare.
///

#include "arude/fs/change.hpp"
#include "arude/fs/detail/read_directory.hpp"
#include "arude/fs/detail/scan_pass.hpp"
#include "arude/fs/entry.hpp"
#include "arude/fs/listing.hpp"
#include "arude/fs/scan_root.hpp"
#include "test/helpers/temp_directory.hpp"
#include "test/helpers/write_text.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <ranges>
#include <stdexcept>
#include <system_error>
#include <tuple>
#include <vector>

#if !(defined _WIN32)
  #include <unistd.h>
#endif // #if !(defined _WIN32)

namespace
{

using arude::fs::change;
using arude::fs::change_kind;
using arude::fs::entry;
using arude::fs::entry_type;
using arude::fs::file_id;
using arude::fs::listing_t;

///
/// Applies changes to a listing, as a consumer keeping its own copy would.
/// \param listing The listing before.
/// \param changes What diff() reported.
/// \return The listing after.
///
auto replay(listing_t listing, const std::vector<change>& changes) -> listing_t
{
  for(const auto& item : changes)
  {
    switch(item.kind)
    {
    case change_kind::existing:
    case change_kind::created: REQUIRE(listing.insert({item.path, item.state}).second); break;
    case change_kind::removed: REQUIRE(listing.erase(item.path) == 1); break;
    case change_kind::modified:
      REQUIRE(listing.contains(item.path));
      listing.insert_or_assign(item.path, item.state);
      break;
    case change_kind::moved:
      REQUIRE(listing.erase(item.from) == 1);
      REQUIRE(listing.insert({item.path, item.state}).second);
      break;
    }
  }
  return listing;
}

///
/// The kinds and paths of a list of changes, which is what most tests check.
///
struct summary_t final
{
  change_kind kind = change_kind::existing;
  std::filesystem::path path;
  std::filesystem::path from;

  auto operator==(const summary_t&) const -> bool = default;
};

///
/// Reduces changes to what a test checks.
/// \param changes The changes.
/// \return Their kinds and paths.
///
auto summarise(const std::vector<change>& changes) -> std::vector<summary_t>
{
  auto result = std::vector<summary_t>{};
  for(const auto& item : changes)
  {
    result.push_back({.kind = item.kind, .path = item.path, .from = item.from});
  }
  return result;
}

///
/// An entry for a listing made by hand.
/// \param type Its type.
/// \param index Its file ID; 0 for none.
/// \param size Its size.
/// \return The entry.
///
auto make_entry(const entry_type type, const std::uint64_t index, const std::uint64_t size = 0) -> entry
{
  return {
    .type = type, .size = size, .id = {.device = index == 0 ? 0U : 1U, .index = index}
  };
}

} // namespace

TEST_CASE("A scan records every entry of a tree, keyed by its full path", "[fs][listing]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_scan_tree"};
  std::filesystem::create_directories(dir.path() / "a" / "b");
  test_helpers::write_text(dir.file("top.txt"), "12345");
  test_helpers::write_text(dir.path() / "a" / "b" / "deep.txt", "1");
  const auto root = arude::fs::scan_root{dir.path()};
  const auto& base = root.base();

  const auto [listing, errors] = arude::fs::scan(root);

  CHECK(errors.empty());
  REQUIRE(listing.size() == 4);
  CHECK(listing.at(base / "top.txt").type == entry_type::file);
  CHECK(listing.at(base / "top.txt").size == 5);
  CHECK(listing.at(base / "top.txt").id != file_id{});
  CHECK(listing.at(base / "a").type == entry_type::directory);
  CHECK(listing.at(base / "a").size == 0);
  CHECK(listing.at(base / "a" / "b").type == entry_type::directory);
  CHECK(listing.at(base / "a" / "b" / "deep.txt").size == 1);

  // The same instant std::filesystem reports, at whatever resolution both see.
  // In microseconds, since libc++ counts file times in __int128, which
  // Catch2 cannot print when a check fails.
  const auto difference = std::chrono::duration_cast<std::chrono::microseconds>(
    listing.at(base / "top.txt").modified - std::filesystem::last_write_time(dir.file("top.txt")));
  CHECK(difference < std::chrono::milliseconds{1});
  CHECK(difference > -std::chrono::milliseconds{1});
}

TEST_CASE("A scan of several roots lists them all in one listing", "[fs][listing]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_scan_roots"};
  std::filesystem::create_directories(dir.path() / "one");
  std::filesystem::create_directories(dir.path() / "two" / "sub");
  test_helpers::write_text(dir.path() / "one" / "a.txt", "");
  test_helpers::write_text(dir.path() / "two" / "sub" / "b.txt", "");
  test_helpers::write_text(dir.path() / "outside.txt", "");

  const auto roots = std::vector{arude::fs::scan_root{dir.path() / "one"}, arude::fs::scan_root{dir.path() / "two"}};
  const auto [listing, errors] = arude::fs::scan(roots);

  CHECK(errors.empty());
  CHECK(
    std::ranges::equal(
      listing | std::views::keys,
      std::vector{
        roots[0].base() / "a.txt",
        roots[1].base() / "sub",
        roots[1].base() / "sub" / "b.txt",
      }));
}

TEST_CASE("A scan does not follow a symbolic link", "[fs][listing]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_scan_symlink"};
  std::filesystem::create_directories(dir.path() / "real");
  test_helpers::write_text(dir.path() / "real" / "file.txt", "x");

  // Windows grants the privilege only to administrators and developer mode.
  auto error = std::error_code{};
  std::filesystem::create_directory_symlink(dir.path() / "real", dir.path() / "link", error);
  if(error)
  {
    SKIP("Symbolic links cannot be created here: " << error.message());
  }

  const auto root = arude::fs::scan_root{dir.path()};
  const auto [listing, errors] = arude::fs::scan(root);

  CHECK(errors.empty());
  CHECK(listing.at(root.base() / "link").type == entry_type::symlink);
  CHECK_FALSE(listing.contains(root.base() / "link" / "file.txt"));
  CHECK(listing.contains(root.base() / "real" / "file.txt"));
}

TEST_CASE("Excludes and a filter leave out an entry, and everything beneath a directory", "[fs][listing]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_scan_filter"};
  std::filesystem::create_directories(dir.path() / ".git" / "objects");
  std::filesystem::create_directories(dir.path() / "src");
  test_helpers::write_text(dir.path() / "src" / "main.cpp", "");
  test_helpers::write_text(dir.path() / "src" / "main.o", "");
  test_helpers::write_text(dir.path() / "src" / "notes.txt", "");

  auto asked = std::vector<std::filesystem::path>{};
  const auto root = arude::fs::scan_root{
    dir.path(),
    {".git", "*.o"},
    [&asked](const std::filesystem::path& relative, [[maybe_unused]] const entry& state) -> bool
    {
      asked.push_back(relative);
      return relative.extension() != ".txt";
             }
  };
  const auto [listing, errors] = arude::fs::scan(root);

  CHECK(errors.empty());
  CHECK(listing.size() == 2);
  CHECK(listing.contains(root.base() / "src"));
  CHECK(listing.contains(root.base() / "src" / "main.cpp"));
  CHECK(
    std::ranges::is_permutation(
      asked,
      std::vector<std::filesystem::path>{
        "src",
        std::filesystem::path{"src"} / "main.cpp",
        std::filesystem::path{"src"} / "notes.txt",
      }));
}

TEST_CASE("A scan reports a root that is not there", "[fs][listing]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_scan_missing"};

  const auto [listing, errors] = arude::fs::scan(arude::fs::scan_root{dir.file("nothing")});

  CHECK(listing.empty());
  REQUIRE(errors.size() == 1);
  CHECK(errors.front().path == dir.file("nothing"));
  CHECK(errors.front().error == std::errc::no_such_file_or_directory);
}

TEST_CASE("A subdirectory that has gone is not an error", "[fs][listing]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_scan_gone"};
  const auto roots = std::array{arude::fs::scan_root{dir.path()}};
  const auto previous = listing_t{};

  // As when a directory is listed by its parent and removed before it is read.
  auto pass = arude::fs::detail::scan_pass{roots, previous, nullptr};
  CHECK(pass.read({.visit = 0, .relative = "vanished"}).empty());

  const auto result = pass.finish();
  CHECK(result.full);
  CHECK(result.after.empty());
  CHECK(result.errors.empty());
}

TEST_CASE("Reading a file as a directory fails", "[fs][listing]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_read_file"};
  test_helpers::write_text(dir.file("file.txt"), "");

  auto error = std::error_code{};
  CHECK(arude::fs::detail::read_directory(dir.file("file.txt"), error).empty());
  CHECK(error);
}

TEST_CASE("Reading one entry reads it as reading its directory does", "[fs][listing]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_read_entry"};
  test_helpers::write_text(dir.file("file.txt"), "abc");

  auto error = std::error_code{};
  const auto items = arude::fs::detail::read_directory(dir.path(), error);
  REQUIRE(items.size() == 1);
  CHECK(arude::fs::detail::read_entry(dir.file("file.txt"), error) == items.front().state);
  CHECK_FALSE(error);

  std::ignore = arude::fs::detail::read_entry(dir.file("nothing"), error);
  CHECK(error == std::errc::no_such_file_or_directory);
}

#if !(defined _WIN32)

TEST_CASE("A directory that cannot be read keeps what the last scan found beneath it", "[fs][listing]")
{
  if(::geteuid() == 0)
  {
    SKIP("Permissions do not stop root.");
  }

  const auto dir = test_helpers::temp_directory{"arude_fs_scan_unreadable"};
  std::filesystem::create_directories(dir.path() / "locked");
  test_helpers::write_text(dir.path() / "locked" / "kept.txt", "");
  test_helpers::write_text(dir.file("after.txt"), "");
  const auto roots = std::array{arude::fs::scan_root{dir.path()}};
  const auto before = arude::fs::scan(roots).listing;

  std::filesystem::permissions(dir.path() / "locked", std::filesystem::perms::none);
  auto pass = arude::fs::detail::scan_pass{roots, before, nullptr};
  pass.read_tree(pass.tasks().front());
  const auto result = pass.finish();
  std::filesystem::permissions(dir.path() / "locked", std::filesystem::perms::owner_all);

  REQUIRE(result.errors.size() == 1);
  CHECK(result.errors.front().path == roots[0].base() / "locked");
  CHECK(result.errors.front().error == std::errc::permission_denied);
  CHECK(result.after == before);
}

#endif // #if !(defined _WIN32)

TEST_CASE("A failed root keeps everything the last scan found", "[fs][listing]")
{
  const auto roots = std::array{arude::fs::scan_root{"unused"}};
  auto before = listing_t{};
  before.insert({std::filesystem::path{"unused"} / "a", make_entry(entry_type::directory, 1)});
  before.insert({std::filesystem::path{"unused"} / "a" / "b", make_entry(entry_type::file, 2)});

  auto pass = arude::fs::detail::scan_pass{roots, before, nullptr};
  pass.fail(pass.tasks().front(), std::make_error_code(std::errc::io_error));
  const auto result = pass.finish();

  CHECK(result.after == before);
  CHECK(result.errors.size() == 1);
}

TEST_CASE("A failed directory keeps only what was beneath it", "[fs][listing]")
{
  const auto roots = std::array{arude::fs::scan_root{"unused"}};
  const auto base = std::filesystem::path{"unused"};
  auto before = listing_t{};
  before.insert({base / "a", make_entry(entry_type::directory, 1)});
  before.insert({base / "a" / "inside", make_entry(entry_type::file, 2)});
  before.insert({base / "a" / "x" / "deeper", make_entry(entry_type::file, 3)});
  before.insert({base / "a-sibling", make_entry(entry_type::file, 4)});
  before.insert({base / "b", make_entry(entry_type::file, 5)});

  auto pass = arude::fs::detail::scan_pass{roots, before, nullptr};
  pass.fail({.visit = 0, .relative = "a"}, std::make_error_code(std::errc::io_error));
  const auto result = pass.finish();

  CHECK(result.after.size() == 2);
  CHECK(result.after.contains(base / "a" / "inside"));
  CHECK(result.after.contains(base / "a" / "x" / "deeper"));
  REQUIRE(result.errors.size() == 1);
  CHECK(result.errors.front().path == base / "a");
}

TEST_CASE("A scan pass counts the directories still to read", "[fs][listing]")
{
  const auto previous = listing_t{};
  auto pass = arude::fs::detail::scan_pass{{}, previous, nullptr};
  pass.add_pending();
  pass.add_pending();
  CHECK_FALSE(pass.finish_one());
  CHECK(pass.finish_one());
  CHECK(pass.tasks().empty());
}

TEST_CASE("A scan pass lets a throwing filter through", "[fs][listing]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_scan_throwing_filter"};
  test_helpers::write_text(dir.file("file.txt"), "");
  const auto roots = std::array{
    arude::fs::scan_root{
                         dir.path(),
                         {},
                         []([[maybe_unused]] const std::filesystem::path& relative, [[maybe_unused]] const entry& state) -> bool
      { throw std::runtime_error{"Filter failed."}; }}
  };
  const auto previous = listing_t{};

  auto pass = arude::fs::detail::scan_pass{roots, previous, nullptr};
  CHECK_THROWS_AS(pass.read(pass.tasks().front()), std::runtime_error);
}

TEST_CASE("Listing the existing entries reports each in path order", "[fs][listing]")
{
  auto listing = listing_t{};
  listing.insert({"b", make_entry(entry_type::file, 1)});
  listing.insert({"a", make_entry(entry_type::directory, 2)});

  CHECK(
    summarise(arude::fs::list_existing(listing)) ==
    std::vector<summary_t>{
      {.kind = change_kind::existing, .path = "a"},
      {.kind = change_kind::existing, .path = "b"}
  });
  CHECK(replay({}, arude::fs::list_existing(listing)) == listing);
}

TEST_CASE("Comparing equal listings finds nothing", "[fs][listing]")
{
  auto listing = listing_t{};
  listing.insert({"a", make_entry(entry_type::file, 1)});

  CHECK(arude::fs::diff(listing, listing).empty());
  CHECK(arude::fs::diff({}, {}).empty());
}

TEST_CASE("Comparing listings finds creations, removals and modifications", "[fs][listing]")
{
  auto before = listing_t{};
  before.insert({"kept", make_entry(entry_type::file, 1, 10)});
  before.insert({"grown", make_entry(entry_type::file, 2, 10)});
  before.insert({"old", make_entry(entry_type::directory, 3)});
  before.insert({std::filesystem::path{"old"} / "child", make_entry(entry_type::file, 4)});
  before.insert({"retyped", make_entry(entry_type::file, 5)});

  auto after = listing_t{};
  after.insert({"kept", make_entry(entry_type::file, 1, 10)});
  after.insert({"grown", make_entry(entry_type::file, 2, 20)});
  after.insert({"new", make_entry(entry_type::directory, 6)});
  after.insert({std::filesystem::path{"new"} / "child", make_entry(entry_type::file, 7)});
  after.insert({"retyped", make_entry(entry_type::directory, 8)});

  const auto changes = arude::fs::diff(before, after);

  CHECK(
    summarise(changes) == std::vector<summary_t>{
                            { .kind = change_kind::removed,                              .path = "retyped"},
                            { .kind = change_kind::removed, .path = std::filesystem::path{"old"} / "child"},
                            { .kind = change_kind::removed,                                  .path = "old"},
                            { .kind = change_kind::created,                                  .path = "new"},
                            { .kind = change_kind::created, .path = std::filesystem::path{"new"} / "child"},
                            { .kind = change_kind::created,                              .path = "retyped"},
                            {.kind = change_kind::modified,                                .path = "grown"},
  });
  CHECK(changes.back().state.size == 20);
  CHECK(replay(before, changes) == after);
}

TEST_CASE("A file replaced under the same path is modified", "[fs][listing]")
{
  auto before = listing_t{};
  before.insert({"saved", make_entry(entry_type::file, 1)});
  auto after = listing_t{};
  after.insert({"saved", make_entry(entry_type::file, 2)});

  CHECK(
    summarise(arude::fs::diff(before, after)) == std::vector<summary_t>{
                                                   {change_kind::modified, "saved", {}}
  });
}

TEST_CASE("Comparing listings matches a removal and a creation of one file as a move", "[fs][listing]")
{
  auto before = listing_t{};
  before.insert({"a", make_entry(entry_type::directory, 1)});
  before.insert({std::filesystem::path{"a"} / "f", make_entry(entry_type::file, 2, 5)});
  before.insert({"g", make_entry(entry_type::file, 3, 5)});

  auto after = listing_t{};
  after.insert({"b", make_entry(entry_type::directory, 1)});
  after.insert({std::filesystem::path{"b"} / "f", make_entry(entry_type::file, 2, 5)});
  after.insert({"h", make_entry(entry_type::file, 3, 6)});

  const auto changes = arude::fs::diff(before, after);

  CHECK(
    summarise(changes) == std::vector<summary_t>{
                            {.kind = change_kind::moved, .path = "b", .from = "a"},
                            {
                             .kind = change_kind::moved,
                             .path = std::filesystem::path{"b"} / "f",
                             .from = std::filesystem::path{"a"} / "f",
                             },
                            {.kind = change_kind::moved, .path = "h", .from = "g"},
                            {.kind = change_kind::modified, .path = "h"},
  });
  CHECK(replay(before, changes) == after);
}

TEST_CASE("Ids that are zero, shared, or of another type are never matched", "[fs][listing]")
{
  auto before = listing_t{};
  before.insert({"no_id", make_entry(entry_type::file, 0)});
  before.insert({"link_1", make_entry(entry_type::file, 7)});
  before.insert({"link_2", make_entry(entry_type::file, 7)});
  before.insert({"was_file", make_entry(entry_type::file, 9)});

  auto after = listing_t{};
  after.insert({"no_id_moved", make_entry(entry_type::file, 0)});
  after.insert({"link_3", make_entry(entry_type::file, 7)});
  after.insert({"now_directory", make_entry(entry_type::directory, 9)});

  const auto changes = arude::fs::diff(before, after);

  CHECK(
    summarise(changes) == std::vector<summary_t>{
                            {.kind = change_kind::removed,      .path = "was_file"},
                            {.kind = change_kind::removed,         .path = "no_id"},
                            {.kind = change_kind::removed,        .path = "link_2"},
                            {.kind = change_kind::removed,        .path = "link_1"},
                            {.kind = change_kind::created,        .path = "link_3"},
                            {.kind = change_kind::created,   .path = "no_id_moved"},
                            {.kind = change_kind::created, .path = "now_directory"},
  });
  CHECK(replay(before, changes) == after);
}

TEST_CASE("A rename on disk is found as a move", "[fs][listing]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_scan_rename"};
  std::filesystem::create_directories(dir.path() / "from");
  test_helpers::write_text(dir.path() / "from" / "file.txt", "content");
  const auto root = arude::fs::scan_root{dir.path()};
  const auto& base = root.base();
  const auto before = arude::fs::scan(root).listing;

  std::filesystem::rename(dir.path() / "from", dir.path() / "to");
  const auto after = arude::fs::scan(root).listing;
  const auto changes = arude::fs::diff(before, after);

  CHECK(
    summarise(changes) == std::vector<summary_t>{
                            {.kind = change_kind::moved, .path = base / "to", .from = base / "from"},
                            {
                             .kind = change_kind::moved,
                             .path = base / "to" / "file.txt",
                             .from = base / "from" / "file.txt",
                             },
  });
  CHECK(replay(before, changes) == after);
}
