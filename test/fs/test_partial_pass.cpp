///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::fs::detail::scan_pass reading only some directories, as a watch
/// does when notifications or rescan() say where to look: what it reads, what
/// it leaves as it was, and that what it hands over fits the listing.
///

#include "arude/fs/change.hpp"
#include "arude/fs/detail/scan_pass.hpp"
#include "arude/fs/entry.hpp"
#include "arude/fs/listing.hpp"
#include "arude/fs/scan_root.hpp"
#include "test/helpers/temp_directory.hpp"
#include "test/helpers/write_text.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <initializer_list>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#if !(defined _WIN32)
  #include <unistd.h>
#endif // #if !(defined _WIN32)

namespace
{

using arude::fs::change_kind;
using arude::fs::listing_t;
using arude::fs::detail::requests_t;
using arude::fs::detail::scan_pass;

using summary_t = std::vector<std::pair<change_kind, std::filesystem::path>>;

///
/// A tree with directories to read and to leave alone, and its listing.
///
class tree final
{
public:
  ///
  /// Ctor, which fills the directory and scans it.
  /// \param name The directory's name, unique among the tests.
  ///
  explicit tree(std::string_view name);

  ///
  /// The root.
  /// \return The roots, one of them.
  ///
  [[nodiscard]] auto roots() const -> const std::array<arude::fs::scan_root, 1>&;

  ///
  /// A path in the tree.
  /// \param relative The path, relative to the base.
  /// \return The path, as the listing spells it.
  ///
  [[nodiscard]] auto at(const std::filesystem::path& relative) const -> std::filesystem::path;

  ///
  /// The listing the tree was scanned to.
  /// \return It.
  ///
  [[nodiscard]] auto before() const -> const listing_t&;

  ///
  /// Runs a partial pass and applies what it hands over to the listing.
  /// \param requests What to read.
  /// \return The changes, sorted, with directories modified left out.
  ///
  [[nodiscard]] auto rescan(const requests_t& requests) -> summary_t;

  ///
  /// The listing after the last rescan().
  /// \return It.
  ///
  [[nodiscard]] auto after() const -> const listing_t&;

  ///
  /// The errors the last rescan() found.
  /// \return Them.
  ///
  [[nodiscard]] auto errors() const -> const std::vector<arude::fs::scan_error>&;

private:
  ///
  /// Fills a root's base with the tree and scans it.
  /// \param root The root.
  /// \return The listing.
  ///
  [[nodiscard]] static auto fill(const arude::fs::scan_root& root) -> listing_t;

  test_helpers::temp_directory dir_;
  std::array<arude::fs::scan_root, 1> roots_;
  listing_t before_;
  listing_t after_;
  std::vector<arude::fs::scan_error> errors_;
};

///
///
tree::tree(const std::string_view name)
  : dir_{name}
  , roots_{arude::fs::scan_root{dir_.path() / "base"}}
  , before_{fill(roots_[0])}
  , after_{before_}
{
}

///
///
auto tree::roots() const -> const std::array<arude::fs::scan_root, 1>&
{
  return roots_;
}

///
///
auto tree::at(const std::filesystem::path& relative) const -> std::filesystem::path
{
  return roots_[0].base() / relative;
}

///
///
auto tree::before() const -> const listing_t&
{
  return before_;
}

///
///
auto tree::rescan(const requests_t& requests) -> summary_t
{
  auto pass = scan_pass{roots_, after_, requests, nullptr};
  for(const auto& task : pass.tasks())
  {
    pass.read_tree(task);
  }
  const auto result = pass.finish();
  REQUIRE(!result.full);
  errors_ = result.errors;

  // Every change applies, and what the part read now holds replaces what it
  // held, without leaving anything beneath what is no longer there.
  const auto changes = arude::fs::diff(result.before, result.after);
  for(const auto& [path, state] : result.before)
  {
    REQUIRE(after_.erase(path) == 1);
  }
  for(const auto& [path, state] : result.after)
  {
    after_.insert_or_assign(path, state);
  }
  for(const auto& [path, state] : after_)
  {
    const auto parent = path.parent_path();
    REQUIRE((parent == roots_[0].base() || after_.contains(parent)));
  }

  auto summary = summary_t{};
  for(const auto& item : changes)
  {
    if(item.kind != change_kind::modified || item.state.type != arude::fs::entry_type::directory)
    {
      summary.emplace_back(item.kind, item.path);
    }
  }
  std::ranges::sort(summary);
  return summary;
}

///
///
auto tree::after() const -> const listing_t&
{
  return after_;
}

///
///
auto tree::errors() const -> const std::vector<arude::fs::scan_error>&
{
  return errors_;
}

///
///
auto tree::fill(const arude::fs::scan_root& root) -> listing_t
{
  const auto& base = root.base();
  std::filesystem::create_directories(base / "a" / "b");
  std::filesystem::create_directories(base / "c");
  test_helpers::write_text(base / "top.txt", "top");
  test_helpers::write_text(base / "a" / "one.txt", "1");
  test_helpers::write_text(base / "a" / "b" / "two.txt", "22");
  test_helpers::write_text(base / "c" / "three.txt", "333");
  return arude::fs::scan(root).listing;
}

///
/// The paths of a tree, relative to the base, joined from components.
/// \param parts The components.
/// \return The path.
///
auto relative(const std::initializer_list<const char*> parts) -> std::filesystem::path
{
  auto path = std::filesystem::path{};
  for(const auto* const part : parts)
  {
    path /= part;
  }
  return path;
}

} // namespace

TEST_CASE("A shallow pass reads a directory and what is new in it, not what was there", "[fs][partial]")
{
  auto files = tree{"arude_fs_partial_shallow"};
  test_helpers::write_text(files.at(relative({"a", "new.txt"})), "");
  test_helpers::write_text(files.at(relative({"a", "one.txt"})), "longer");
  std::filesystem::create_directories(files.at(relative({"a", "d"})));
  test_helpers::write_text(files.at(relative({"a", "d", "x.txt"})), "");
  test_helpers::write_text(files.at(relative({"a", "b", "two.txt"})), "not read");

  const auto changes = files.rescan({
    {files.at("a"), false}
  });

  CHECK(
    changes == summary_t{
                 { change_kind::created,          files.at(relative({"a", "d"}))},
                 { change_kind::created, files.at(relative({"a", "d", "x.txt"}))},
                 { change_kind::created,    files.at(relative({"a", "new.txt"}))},
                 {change_kind::modified,    files.at(relative({"a", "one.txt"}))},
  });
  CHECK(
    files.after().at(files.at(relative({"a", "b", "two.txt"}))) ==
    files.before().at(files.at(relative({"a", "b", "two.txt"}))));
  CHECK(files.errors().empty());
}

TEST_CASE("A deep pass reads everything beneath a directory again", "[fs][partial]")
{
  auto files = tree{"arude_fs_partial_deep"};
  test_helpers::write_text(files.at(relative({"a", "b", "two.txt"})), "now read");
  test_helpers::write_text(files.at(relative({"c", "three.txt"})), "not read");

  CHECK(
    files.rescan({
      {files.at("a"), true}
  }) == summary_t{{change_kind::modified, files.at(relative({"a", "b", "two.txt"}))}});
  CHECK(
    files.after().at(files.at(relative({"c", "three.txt"}))) ==
    files.before().at(files.at(relative({"c", "three.txt"}))));
}

TEST_CASE("A pass finds what went from a directory, and a directory that went", "[fs][partial]")
{
  auto files = tree{"arude_fs_partial_removed"};

  SECTION("A subdirectory")
  {
    std::filesystem::remove_all(files.at(relative({"a", "b"})));
    CHECK(
      files.rescan({
        {files.at("a"), false}
    }) == summary_t{
                                      {change_kind::removed, files.at(relative({"a", "b"}))},
                                      {change_kind::removed, files.at(relative({"a", "b", "two.txt"}))},
                                    });
  }

  SECTION("The directory itself")
  {
    std::filesystem::remove_all(files.at("a"));
    CHECK(
      files.rescan({
        {files.at("a"), false}
    }) == summary_t{
                                      {change_kind::removed, files.at("a")},
                                      {change_kind::removed, files.at(relative({"a", "b"}))},
                                      {change_kind::removed, files.at(relative({"a", "b", "two.txt"}))},
                                      {change_kind::removed, files.at(relative({"a", "one.txt"}))},
                                    });
    CHECK(files.errors().empty());
  }

  SECTION("The directory itself, and its parent, asked for together")
  {
    std::filesystem::remove_all(files.at("a"));
    CHECK(
      files
        .rescan({
          { files.at(""), false},
          {files.at("a"), false}
    })
        .size() == 4);
  }

  SECTION("The base")
  {
    std::filesystem::remove_all(files.at(""));
    CHECK(
      files
        .rescan({
          {files.at(""), false}
    })
        .size() == 7);
    REQUIRE(files.errors().size() == 1);
    CHECK(files.errors().front().error == std::errc::no_such_file_or_directory);
  }
}

TEST_CASE("A pass reads afresh a directory replaced by another", "[fs][partial]")
{
  auto files = tree{"arude_fs_partial_replaced"};

  SECTION("By a file")
  {
    std::filesystem::remove_all(files.at("c"));
    test_helpers::write_text(files.at("c"), "");
    CHECK(
      files.rescan({
        {files.at("c"), false}
    }) == summary_t{
                                      {change_kind::created, files.at("c")},
                                      {change_kind::removed, files.at("c")},
                                      {change_kind::removed, files.at(relative({"c", "three.txt"}))},
                                    });
  }

  SECTION("By a directory")
  {
    // The old one is read beneath its new name only once its parent is.
    std::filesystem::rename(files.at("c"), files.at("old_c"));
    std::filesystem::create_directories(files.at("c"));
    test_helpers::write_text(files.at(relative({"c", "four.txt"})), "");
    CHECK(
      files.rescan({
        {files.at("c"), false}
    }) == summary_t{
                                      {change_kind::created, files.at(relative({"c", "four.txt"}))},
                                      {change_kind::removed, files.at(relative({"c", "three.txt"}))},
                                    });
  }
}

TEST_CASE("A pass finds a move between two directories it reads", "[fs][partial]")
{
  auto files = tree{"arude_fs_partial_move"};
  std::filesystem::rename(files.at(relative({"a", "b"})), files.at(relative({"c", "b"})));

  CHECK(
    files.rescan({
      {files.at("a"), false},
      {files.at("c"), false}
  }) ==
    summary_t{
      {change_kind::moved, files.at(relative({"c", "b"}))},
      {change_kind::moved, files.at(relative({"c", "b", "two.txt"}))},
    });
  CHECK(files.after() == arude::fs::scan(files.roots()).listing);
}

TEST_CASE("A pass reads the directory a path that is not a listed directory is in", "[fs][partial]")
{
  auto files = tree{"arude_fs_partial_nearest"};

  SECTION("A file")
  {
    test_helpers::write_text(files.at("top.txt"), "changed");
    CHECK(
      files.rescan({
        {files.at("top.txt"), true}
    }) == summary_t{{change_kind::modified, files.at("top.txt")}});
  }

  SECTION("Something new, beneath something new")
  {
    std::filesystem::create_directories(files.at(relative({"c", "new", "deeper"})));
    CHECK(
      files.rescan({
        {files.at(relative({"c", "new", "deeper"})), true}
    }) ==
      summary_t{
        {change_kind::created, files.at(relative({"c", "new"}))},
        {change_kind::created, files.at(relative({"c", "new", "deeper"}))},
      });
  }

  SECTION("Something in none of the roots")
  {
    const auto& previous = files.before();
    auto pass = scan_pass{files.roots(), previous, {{"elsewhere", true}}, nullptr};
    CHECK(pass.tasks().empty());
    const auto result = pass.finish();
    CHECK(result.before.empty());
    CHECK(result.after.empty());
  }
}

TEST_CASE("A pass reads nothing for a path its excludes leave out", "[fs][partial]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_partial_excluded_path"};
  std::filesystem::create_directories(dir.path() / "keep");
  std::filesystem::create_directories(dir.path() / "skip" / "deeper");
  test_helpers::write_text(dir.path() / "keep" / "movie.part", "");
  test_helpers::write_text(dir.path() / "skip" / "deeper" / "file.txt", "");

  const auto roots = std::array{
    arude::fs::scan_root{dir.path(), {"skip/", "*.part"}}
  };
  const auto& base = roots[0].base();
  const auto previous = arude::fs::scan(roots).listing;

  // Excluded itself, beneath something excluded, or not there at all.
  for(const auto& path : {
        base / "keep" / "movie.part",
        base / "skip",
        base / "skip" / "deeper",
        base / "skip" / "deeper" / "file.txt",
        base / "keep" / "missing.txt",
      })
  {
    auto pass = scan_pass{roots, previous, {{path, true}}, nullptr};
    CHECK(pass.tasks().empty());
  }

  // Something new on the way to which nothing is excluded.
  std::filesystem::create_directories(dir.path() / "keep" / "new" / "deeper");
  auto pass = scan_pass{roots, previous, {{base / "keep" / "new" / "deeper", true}}, nullptr};
  REQUIRE(pass.tasks().size() == 1);
  CHECK(pass.tasks().front().relative == "keep");
  CHECK(pass.tasks().front().mode == arude::fs::detail::read_mode::shallow);
}

TEST_CASE("A pass reads a directory asked for and one beneath it once each", "[fs][partial]")
{
  auto files = tree{"arude_fs_partial_nested"};
  const auto& previous = files.before();

  SECTION("Both shallow, and both read")
  {
    auto pass = scan_pass{
      files.roots(), previous, {{files.at(""), false}, {files.at("a"), false}},
        nullptr
    };
    CHECK(pass.tasks().size() == 2);

    test_helpers::write_text(files.at("top.txt"), "changed");
    test_helpers::write_text(files.at(relative({"a", "new.txt"})), "");
    CHECK(
      files.rescan({
        { files.at(""), false},
        {files.at("a"), false}
    }) ==
      summary_t{
        {change_kind::created, files.at(relative({"a", "new.txt"}))},
        {change_kind::modified, files.at("top.txt")},
      });
  }

  SECTION("The outer deep, which covers the inner")
  {
    auto pass = scan_pass{
      files.roots(), previous, {{files.at(""), true}, {files.at("a"), false}},
        nullptr
    };
    CHECK(pass.tasks().size() == 1);
  }
}

TEST_CASE("A pass leaves what it could not read as it was", "[fs][partial]")
{
  auto files = tree{"arude_fs_partial_failed"};
  const auto& previous = files.before();

  SECTION("A directory asked for")
  {
    auto pass = scan_pass{files.roots(), previous, {{files.at("a"), true}}, nullptr};
    pass.fail(pass.tasks().front(), std::make_error_code(std::errc::io_error));
    const auto result = pass.finish();
    CHECK(result.before.empty());
    CHECK(result.after.empty());
    CHECK(result.errors.size() == 1);
  }

  SECTION("A directory beneath one asked for")
  {
    auto pass = scan_pass{files.roots(), previous, {{files.at("a"), true}}, nullptr};
    const auto next = pass.read(pass.tasks().front());
    REQUIRE(next.size() == 1);
    pass.fail(next.front(), std::make_error_code(std::errc::io_error));
    const auto result = pass.finish();
    CHECK(result.after.contains(files.at(relative({"a", "b", "two.txt"}))));
    CHECK(arude::fs::diff(result.before, result.after).empty());
  }

#if !(defined _WIN32)
  SECTION("A directory that cannot be read")
  {
    if(::geteuid() == 0)
    {
      SKIP("Permissions do not stop root.");
    }
    std::filesystem::permissions(files.at("a"), std::filesystem::perms::none);
    const auto changes = files.rescan({
      {files.at("a"), false}
    });
    std::filesystem::permissions(files.at("a"), std::filesystem::perms::owner_all);

    CHECK(changes.empty());
    REQUIRE(files.errors().size() == 1);
    CHECK(files.errors().front().error == std::errc::permission_denied);
  }

  SECTION("A directory that cannot be examined")
  {
    if(::geteuid() == 0)
    {
      SKIP("Permissions do not stop root.");
    }
    std::filesystem::permissions(files.at("a"), std::filesystem::perms::none);
    const auto changes = files.rescan({
      {files.at(relative({"a", "b"})), false}
    });
    std::filesystem::permissions(files.at("a"), std::filesystem::perms::owner_all);

    CHECK(changes.empty());
    REQUIRE(files.errors().size() == 1);
    CHECK(files.errors().front().path == files.at(relative({"a", "b"})));
  }
#endif // #if !(defined _WIN32)
}

TEST_CASE("A pass drops a directory excluded since it was listed", "[fs][partial]")
{
  const auto dir = test_helpers::temp_directory{"arude_fs_partial_excluded"};
  std::filesystem::create_directories(dir.path() / "keep");
  std::filesystem::create_directories(dir.path() / "skip");
  test_helpers::write_text(dir.path() / "skip" / "file.txt", "");
  const auto previous = arude::fs::scan(arude::fs::scan_root{dir.path()}).listing;

  const auto roots = std::array{
    arude::fs::scan_root{dir.path(), {"skip"}}
  };
  const auto& base = roots[0].base();
  auto pass = scan_pass{roots, previous, {{base / "skip", false}}, nullptr};
  for(const auto& task : pass.tasks())
  {
    pass.read_tree(task);
  }
  const auto result = pass.finish();

  CHECK(result.before.size() == 2);
  CHECK(result.after.empty());
}
