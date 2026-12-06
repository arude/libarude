///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// discover_addons(): locations, override by id, problems and trust.
///

#include "arude/script/addon/addon_locations.hpp"
#include "arude/script/context_options.hpp"
#include "arude/script/folder_backend.hpp"
#include "arude/script/script_error.hpp"
#include "arude/script/vfs_backend.hpp"
#include "test/helpers/temp_directory.hpp"
#include "test/helpers/write_text.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace
{

///
/// Writes a file, making the folders it needs.
/// \param path The file.
/// \param text What it holds.
///
auto put(const std::filesystem::path& path, const std::string_view text) -> void
{
  std::filesystem::create_directories(path.parent_path());
  test_helpers::write_text(path, text);
}

///
/// Writes an addon: its manifest and its entry file.
/// \param location The location's folder.
/// \param id Its id, and its folder's name.
/// \param name Its name, to tell copies apart.
/// \param api The api level it was written for.
///
auto put_addon(
  const std::filesystem::path& location, const std::string_view id, const std::string_view name, const int api = 1)
  -> void
{
  put(
    location / id / "addon.toml",
    std::format(
      "[addon]\nversion = 1\nid = \"{}\"\nname = \"{}\"\naddon_version = \"1.0\"\napi = {}\n", id, name, api));
  put(location / id / "main.lua", "return {}");
}

///
/// \param origin Its origin.
/// \param folder Its folder.
/// \return A location served from the folder.
///
auto location_at(const arude::script::addon_origin origin, const std::filesystem::path& folder)
  -> arude::script::addon_location
{
  return arude::script::addon_location{
    .origin = origin, .files = std::make_shared<const arude::script::folder_backend>(folder)};
}

///
/// \param found What discovery found.
/// \param id A folder's name.
/// \return The message of the problem with it, or empty if there is none.
///
auto problem_with(const arude::script::addon_discovery& found, const std::string_view id) -> std::string
{
  const auto problem = std::ranges::find(found.problems, id, &arude::script::addon_problem::id);
  return problem == found.problems.end() ? std::string{} : problem->message;
}

} // namespace

SCENARIO("Addons are discovered in their locations, a higher origin replacing a lower", "[script][addons]")
{
  GIVEN("bundled, user and development locations, one of them missing")
  {
    const auto bundled = test_helpers::temp_directory{"addons_bundled"};
    const auto user = test_helpers::temp_directory{"addons_user"};
    put_addon(bundled.path(), "player_ui", "Bundled player UI");
    put_addon(bundled.path(), "subtitles", "Bundled subtitles");
    put_addon(user.path(), "player_ui", "My player UI");
    put(user.path() / "player_ui" / "icons" / "play.svg", "<svg/>");
    put(user.path() / "notes.txt", "a file, not an addon");
    put(user.path() / ".git" / "config", "a hidden folder");
    const auto locations = std::vector{
      location_at(arude::script::addon_origin::bundled, bundled.path()),
      location_at(arude::script::addon_origin::development, user.path() / "missing"),
      location_at(arude::script::addon_origin::user, user.path()),
    };
    auto asked = std::vector<std::string>{};
    const auto found = arude::script::discover_addons(
      locations,
      arude::script::application_info{},
      [&asked](const arude::script::discovered_addon& addon) -> bool
      {
        asked.push_back(addon.manifest.id);
        return addon.origin == arude::script::addon_origin::bundled;
      });

    THEN("each id is found once, by id, from the highest origin holding it")
    {
      REQUIRE(found.problems.empty());
      REQUIRE(found.addons.size() == 2);
      const auto& player_ui = found.addons[0];
      REQUIRE(player_ui.manifest.name == "My player UI");
      REQUIRE(player_ui.origin == arude::script::addon_origin::user);
      REQUIRE(player_ui.replaces == arude::script::addon_origin::bundled);
      REQUIRE(found.addons[1].manifest.name == "Bundled subtitles");
      REQUIRE_FALSE(found.addons[1].replaces.has_value());
    }

    THEN("each addon's files are its own folder")
    {
      const auto& files = *found.addons[0].files;
      REQUIRE(files.read("icons/play.svg").value() == "<svg/>");
      REQUIRE(
        files.list("").value() == std::vector<arude::script::vfs_entry>{
                                    {.name = "addon.toml", .directory = false},
                                    {     .name = "icons",  .directory = true},
                                    {  .name = "main.lua", .directory = false},
      });
      REQUIRE_FALSE(files.is_writable());
    }

    THEN("the trust hook was asked about each addon found")
    {
      REQUIRE(asked.size() == 2);
      REQUIRE_FALSE(found.addons[0].trusted);
      REQUIRE(found.addons[1].trusted);
    }
  }
}

SCENARIO("Folders that are not usable addons are reported", "[script][addons]")
{
  GIVEN("a location of broken addons, over a bundled one with a good copy")
  {
    const auto bundled = test_helpers::temp_directory{"addons_good"};
    const auto user = test_helpers::temp_directory{"addons_broken"};
    put_addon(bundled.path(), "broken_copy", "The original");
    put(user.path() / "broken_copy" / "addon.toml", "[addon]\nversion = 1\nid = \"broken_copy\"\n");
    put(user.path() / "no_manifest" / "main.lua", "return {}");
    put_addon(user.path(), "renamed", "Renamed");
    std::filesystem::rename(user.path() / "renamed", user.path() / "elsewhere");
    put_addon(user.path(), "too_new", "Too new", 3);
    put_addon(user.path(), "no_main", "No main");
    std::filesystem::remove(user.path() / "no_main" / "main.lua");
    auto application = arude::script::application_info{};
    application.api_level = 2;
    const auto locations = std::vector{
      location_at(arude::script::addon_origin::user, user.path()),
      location_at(arude::script::addon_origin::bundled, bundled.path()),
    };
    const auto found = arude::script::discover_addons(locations, application);

    THEN("each problem says what is wrong, and a broken copy still replaces its original")
    {
      REQUIRE(found.addons.empty());
      REQUIRE(found.problems.size() == 5);
      REQUIRE(problem_with(found, "broken_copy").contains("invalid manifest"));
      REQUIRE(problem_with(found, "no_manifest") == "it has no addon.toml");
      REQUIRE(problem_with(found, "elsewhere").contains("folder is named 'elsewhere'"));
      REQUIRE(problem_with(found, "too_new") == "it was written for api level 3, and the application accepts 1 to 2");
      REQUIRE(problem_with(found, "no_main") == "its entry file main.lua could not be read");
    }
  }

  GIVEN("two locations of the same origin holding the same id")
  {
    const auto first = test_helpers::temp_directory{"addons_first"};
    const auto second = test_helpers::temp_directory{"addons_second"};
    put_addon(first.path(), "twice", "First");
    put_addon(second.path(), "twice", "Second");
    const auto locations = std::vector{
      location_at(arude::script::addon_origin::bundled, first.path()),
      location_at(arude::script::addon_origin::bundled, second.path()),
    };
    const auto found = arude::script::discover_addons(locations, arude::script::application_info{});

    THEN("the first stands and the second is a problem")
    {
      REQUIRE(found.addons.size() == 1);
      REQUIRE(found.addons[0].manifest.name == "First");
      REQUIRE(problem_with(found, "twice") == "a second addon 'twice' was found among the bundled addons");
    }
  }
}

SCENARIO("An addon found in a writable location sees only its own folder of it", "[script][addons]")
{
  GIVEN("an addon in a location whose backend can be written")
  {
    const auto folder = test_helpers::temp_directory{"addons_writable"};
    put_addon(folder.path(), "notes", "Notes");
    const auto locations = std::vector{
      arude::script::addon_location{
                                    .origin = arude::script::addon_origin::development,
                                    .files =
          std::make_shared<arude::script::folder_backend>(folder.path(), arude::script::folder_access::read_write)}
    };
    const auto found = arude::script::discover_addons(locations, arude::script::application_info{});
    REQUIRE(found.addons.size() == 1);
    const auto& files = *found.addons.front().files;

    THEN("its files are written, described and removed inside its folder, whose top cannot be removed")
    {
      REQUIRE(files.is_writable());
      REQUIRE(files.write("cache/list.txt", "x", arude::script::write_mode::replace).has_value());
      REQUIRE(std::filesystem::exists(folder.path() / "notes" / "cache" / "list.txt"));
      REQUIRE(files.info("cache/list.txt").value().size == 1);
      REQUIRE(files.info("").value().directory);
      REQUIRE(files.remove("cache/list.txt").has_value());
      REQUIRE(files.remove("").error() == arude::script::script_error::not_found);
    }

    THEN("the host finds its files on disk")
    {
      REQUIRE(files.native_path("main.lua") == folder.path() / "notes" / "main.lua");
    }
  }
}
