///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::fs::scan_root: its base, what its excludes leave out, its filter,
/// and the checks a watch makes on several of them.
///

#include "arude/fs/entry.hpp"
#include "arude/fs/scan_root.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace
{

using arude::fs::entry;
using arude::fs::entry_type;
using arude::fs::scan_root;

inline constexpr auto file = entry{.type = entry_type::file};
inline constexpr auto directory = entry{.type = entry_type::directory};

///
/// A relative path from components, so a test reads the same on every
/// platform.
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

TEST_CASE("A scan root keeps its base normalised and its excludes as given", "[fs][scan_root]")
{
  const auto root = scan_root{
    std::filesystem::path{"media"}
    / "movies" / ".." / "shows" / "", {"*.part", ".git/"}
  };

  CHECK(root.base() == std::filesystem::path{"media"} / "shows");
  CHECK(std::ranges::equal(root.excludes(), std::vector<std::string>{"*.part", ".git/"}));
  CHECK_FALSE(root.filter());
  CHECK(scan_root{"/"}.base() == std::filesystem::path{"/"});
}

TEST_CASE("An exclude without a separator matches a name at any depth", "[fs][scan_root]")
{
  const auto root = scan_root{
    "base", {".git", "*.part", "file?.txt", "*"}
  };
  const auto names = scan_root{
    "base", {".git", "*.part", "file?.txt"}
  };

  CHECK_FALSE(names.includes(relative({".git"}), directory));
  CHECK_FALSE(names.includes(relative({"deep", "down", ".git"}), directory));
  CHECK_FALSE(names.includes(relative({"movie.mkv.part"}), file));
  CHECK_FALSE(names.includes(relative({"a", ".part"}), file));
  CHECK_FALSE(names.includes(relative({"file1.txt"}), file));
  CHECK(names.includes(relative({"file10.txt"}), file));
  CHECK(names.includes(relative({"file.txt"}), file));
  CHECK(names.includes(relative({".gitignore"}), file));
  CHECK(names.includes(relative({"part"}), file));
  CHECK(names.includes(relative({".git", "x"}), file)); // Never asked: .git is not read.
  CHECK_FALSE(root.includes(relative({"anything"}), file));
}

TEST_CASE("A star matches any run of characters within one name", "[fs][scan_root]")
{
  const auto root = scan_root{
    "base", {"a*b*c", "**x"}
  };

  CHECK_FALSE(root.includes(relative({"abc"}), file));
  CHECK_FALSE(root.includes(relative({"aXXbYYc"}), file));
  CHECK_FALSE(root.includes(relative({"abbbc"}), file));
  CHECK(root.includes(relative({"abcd"}), file));
  CHECK(root.includes(relative({"acb"}), file));
  CHECK_FALSE(root.includes(relative({"x"}), file));
  CHECK_FALSE(root.includes(relative({"xx"}), file));
}

TEST_CASE("A trailing separator matches directories only", "[fs][scan_root]")
{
  const auto root = scan_root{"base", {"cache/"}};

  CHECK_FALSE(root.includes(relative({"cache"}), directory));
  CHECK_FALSE(root.includes(relative({"a", "cache"}), directory));
  CHECK(root.includes(relative({"cache"}), file));
}

TEST_CASE("A separator at the start or within anchors an exclude at the base", "[fs][scan_root]")
{
  const auto root = scan_root{
    "base", {"/incoming", "photos/*/thumbs", "a/**/z", "logs/**", "**/@eaDir"}
  };

  CHECK_FALSE(root.includes(relative({"incoming"}), directory));
  CHECK(root.includes(relative({"x", "incoming"}), directory));

  CHECK_FALSE(root.includes(relative({"photos", "2026", "thumbs"}), directory));
  CHECK(root.includes(relative({"photos", "thumbs"}), directory));
  CHECK(root.includes(relative({"photos", "2026", "06", "thumbs"}), directory));
  CHECK(root.includes(relative({"x", "photos", "2026", "thumbs"}), directory));

  CHECK_FALSE(root.includes(relative({"a", "z"}), file));
  CHECK_FALSE(root.includes(relative({"a", "b", "c", "z"}), file));
  CHECK(root.includes(relative({"a", "b", "c"}), file));
  CHECK(root.includes(relative({"b", "z"}), file));

  CHECK_FALSE(root.includes(relative({"logs", "today.txt"}), file));
  CHECK(root.includes(relative({"logs"}), directory));

  CHECK_FALSE(root.includes(relative({"@eaDir"}), directory));
  CHECK_FALSE(root.includes(relative({"a", "b", "@eaDir"}), directory));
}

TEST_CASE("An empty exclude matches nothing", "[fs][scan_root]")
{
  const auto root = scan_root{
    "base", {"", "/"}
  };

  CHECK(root.includes(relative({"a"}), file));
  CHECK(root.includes(relative({"a"}), directory));
}

TEST_CASE("A filter decides about what the excludes leave in", "[fs][scan_root]")
{
  auto asked = std::vector<std::filesystem::path>{};
  const auto root = scan_root{
    "base",
    {"*.tmp"},
    [&asked](const std::filesystem::path& path, const entry& state) -> bool
    {
      asked.push_back(path);
      return state.type == entry_type::directory || path.extension() == ".mkv";
    }};

  CHECK(root.includes(relative({"movie.mkv"}), file));
  CHECK_FALSE(root.includes(relative({"notes.txt"}), file));
  CHECK_FALSE(root.includes(relative({"x.tmp"}), file));
  CHECK(root.includes(relative({"folder"}), directory));
  CHECK(asked == std::vector<std::filesystem::path>{"movie.mkv", "notes.txt", "folder"});
}

TEST_CASE("Roots can be made from a range of paths", "[fs][scan_root]")
{
  STATIC_REQUIRE(arude::fs::scan_roots_c<std::vector<scan_root>>);
  STATIC_REQUIRE(arude::fs::scan_roots_c<std::array<std::filesystem::path, 2>>);
  STATIC_REQUIRE(arude::fs::scan_roots_c<std::vector<std::string>&>);
  STATIC_REQUIRE_FALSE(arude::fs::scan_roots_c<std::filesystem::path>);
  STATIC_REQUIRE_FALSE(arude::fs::scan_roots_c<const std::filesystem::path&>);
  STATIC_REQUIRE_FALSE(arude::fs::scan_roots_c<scan_root>);

  const auto roots =
    arude::fs::detail::to_scan_roots(std::array{std::filesystem::path{"a"}, std::filesystem::path{"b"}});
  REQUIRE(roots.size() == 2);
  CHECK(roots[1].base() == "b");
}

TEST_CASE("Roots within one another are found", "[fs][scan_root]")
{
  const auto base = std::filesystem::path{"media"};

  CHECK_FALSE(arude::fs::detail::find_nested(std::vector{scan_root{base / "a"}, scan_root{base / "b"}}));
  CHECK_FALSE(arude::fs::detail::find_nested(std::vector{scan_root{base / "a"}, scan_root{base / "ab"}}));
  CHECK(
    arude::fs::detail::find_nested(std::vector{scan_root{base / "a" / "inner"}, scan_root{base / "a"}}) ==
    std::pair<std::size_t, std::size_t>{1, 0});
  CHECK(
    arude::fs::detail::find_nested(std::vector{scan_root{base / "a"}, scan_root{base / "x" / ".." / "a" / ""}}) ==
    std::pair<std::size_t, std::size_t>{0, 1});
}

TEST_CASE("An exclude can be asked about without the filter", "[fs][scan_root]")
{
  auto asked = false;
  const auto root = scan_root{
    "base",
    {"cache/", "*.part"},
    [&asked]([[maybe_unused]] const std::filesystem::path& path, [[maybe_unused]] const entry& state) -> bool
    {
      asked = true;
      return false;
      }
  };

  CHECK(root.excluded(relative({"a", "cache"}), entry_type::directory));
  CHECK_FALSE(root.excluded(relative({"a", "cache"}), entry_type::file));
  CHECK(root.excluded(relative({"x.part"}), entry_type::file));
  CHECK_FALSE(root.excluded(relative({"x.mkv"}), entry_type::file));
  CHECK_FALSE(asked);
}

TEST_CASE("A root may lie where another excludes it", "[fs][scan_root]")
{
  const auto base = std::filesystem::path{"media"};

  CHECK_FALSE(
    arude::fs::detail::find_nested(
      std::vector{
        scan_root{base, {"/a"}},
        scan_root{base / "a" / "keep"}
  }));
  CHECK_FALSE(
    arude::fs::detail::find_nested(
      std::vector{
        scan_root{base, {"a/"}},
        scan_root{base / "a"}
  }));
  CHECK(
    arude::fs::detail::find_nested(
      std::vector{
        scan_root{base, {"/b"}},
        scan_root{base / "a" / "keep"}
  }) == std::pair<std::size_t, std::size_t>{0, 1});
  CHECK(
    arude::fs::detail::find_nested(
      std::vector{
        scan_root{base, {"/a"}},
        scan_root{base}
  }) == std::pair<std::size_t, std::size_t>{0, 1});
}

TEST_CASE("A path lies beneath a directory only strictly", "[fs][scan_root]")
{
  const auto base = std::filesystem::path{"base"};

  CHECK(arude::fs::detail::is_beneath(base / "a", base));
  CHECK(arude::fs::detail::is_beneath(base / "a" / "b", base));
  CHECK_FALSE(arude::fs::detail::is_beneath(base, base));
  CHECK_FALSE(arude::fs::detail::is_beneath(std::filesystem::path{"based"} / "a", base));
  CHECK_FALSE(arude::fs::detail::is_beneath(base, base / "a"));
}
