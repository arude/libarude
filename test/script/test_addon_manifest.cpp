///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Addon versions, requirements and manifests.
///

#include "arude/script/addon/addon_manifest.hpp"
#include "arude/script/addon/addon_version.hpp"
#include "arude/script/script_error.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstdint>
#include <format>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace
{

///
/// A manifest with every required field, and whatever else is given.
/// \param extra Further lines for the [addon] table.
/// \return The manifest's text.
///
auto manifest_with(const std::string_view extra) -> std::string
{
  return std::format(
    "[addon]\nversion = 1\nid = \"subtitle_tools\"\nname = \"Subtitle tools\"\naddon_version = \"1.2.0\"\napi = "
    "1\n{}\n",
    extra);
}

///
/// \param text A manifest.
/// \return The message parse_addon_manifest() fails with, or nothing if it
///         does not fail with script_error::invalid_manifest.
///
auto failure_of(const std::string& text) -> std::string
{
  try
  {
    std::ignore = arude::script::parse_addon_manifest(text);
  }
  catch(const arude::script::exception_t& error)
  {
    if(error.data() == arude::script::script_error::invalid_manifest)
    {
      return error.str();
    }
  }
  return {};
}

///
/// \param text A requirement.
/// \return It, read.
/// \throws std::invalid_argument If it does not parse.
///
auto requirement_of(const std::string_view text) -> arude::script::addon_requirement
{
  auto requirement = arude::script::parse_addon_requirement(text);
  if(!requirement)
  {
    throw std::invalid_argument{std::format("'{}' is not a requirement", text)};
  }
  return *requirement;
}

} // namespace

SCENARIO("Addon versions are read and compared", "[script][addons]")
{
  using arude::script::addon_version;
  using arude::script::parse_addon_version;

  THEN("one to three numbers make a version, the parts left out being 0")
  {
    REQUIRE(parse_addon_version("1") == addon_version{1, 0, 0});
    REQUIRE(parse_addon_version("1.2") == addon_version{1, 2, 0});
    REQUIRE(parse_addon_version("10.20.30") == addon_version{10, 20, 30});
    REQUIRE(arude::script::to_string(addon_version{1, 2, 0}) == "1.2.0");
  }

  THEN("anything else is not one")
  {
    const auto text =
      GENERATE(std::string_view{""}, ".", "1.", ".1", "1.2.3.4", "a", "1.x", "-1", "+1", "1 .2", "99999999999");
    REQUIRE_FALSE(parse_addon_version(text).has_value());
  }

  THEN("versions compare part by part, major first")
  {
    REQUIRE(addon_version{1, 9, 9} < addon_version{2, 0, 0});
    REQUIRE(addon_version{1, 2, 3} < addon_version{1, 3, 0});
    REQUIRE(addon_version{1, 2, 3} == addon_version{1, 2, 3});
  }
}

SCENARIO("Addon requirements are read and checked against versions", "[script][addons]")
{
  using arude::script::addon_version;
  using arude::script::parse_addon_requirement;

  THEN("an id alone accepts every version")
  {
    const auto requirement = requirement_of("libfoo");
    REQUIRE(requirement.id == "libfoo");
    REQUIRE(requirement.accepts(addon_version{0, 0, 1}));
  }

  THEN("constraints separated by commas must all hold")
  {
    const auto requirement = requirement_of("  libfoo >=1.0, <2.0 ");
    REQUIRE(requirement.accepts(addon_version{1, 0, 0}));
    REQUIRE(requirement.accepts(addon_version{1, 9, 9}));
    REQUIRE_FALSE(requirement.accepts(addon_version{0, 9, 0}));
    REQUIRE_FALSE(requirement.accepts(addon_version{2, 0, 0}));
    REQUIRE(arude::script::to_string(requirement) == "libfoo >=1.0.0, <2.0.0");
  }

  THEN("every comparison is understood, with or without a space")
  {
    REQUIRE(requirement_of("a=1").accepts(addon_version{1, 0, 0}));
    REQUIRE(requirement_of("a ==1.2").accepts(addon_version{1, 2, 0}));
    REQUIRE_FALSE(requirement_of("a == 1.2").accepts(addon_version{1, 2, 1}));
    REQUIRE(requirement_of("a > 1").accepts(addon_version{1, 0, 1}));
    REQUIRE(requirement_of("a <= 1").accepts(addon_version{1, 0, 0}));
    REQUIRE_FALSE(requirement_of("a <= 1").accepts(addon_version{1, 0, 1}));
    REQUIRE(arude::script::to_string(requirement_of("a =1, >0.5, <=2")) == "a ==1.0.0, >0.5.0, <=2.0.0");
  }

  THEN("malformed requirements are not read")
  {
    const auto text = GENERATE(std::string_view{""}, "   ", ">=1.0", "a >=", "a ~1.0", "a >=1.0,", "a >=x");
    REQUIRE_FALSE(parse_addon_requirement(text).has_value());
  }
}

SCENARIO("A manifest is read with its defaults", "[script][addons]")
{
  GIVEN("a manifest with only what is required")
  {
    const auto manifest = arude::script::parse_addon_manifest(manifest_with(""));

    THEN("the rest takes its default")
    {
      REQUIRE(manifest.id == "subtitle_tools");
      REQUIRE(manifest.name == "Subtitle tools");
      REQUIRE(manifest.version == arude::script::addon_version{1, 2, 0});
      REQUIRE(manifest.api == 1);
      REQUIRE(manifest.main == "main.lua");
      REQUIRE(manifest.dependencies.empty());
      REQUIRE_FALSE(manifest.load_on_demand);
      REQUIRE(manifest.commands.empty());
    }
  }

  GIVEN("a manifest with everything")
  {
    const auto manifest = arude::script::parse_addon_manifest(manifest_with(R"toml(
authors = ["Someone"]
main = "src/main.lua"
dependencies = ["libfoo >=1.0"]
optional_dependencies = ["libbar"]
conflicts = ["oldsubs <2"]
load_before = ["player_ui"]
load_after = ["themes"]
load_on_demand = true
saved_variables = ["SubtitleToolsDB"]
permissions = ["vfs.data", "qml.trusted"]
unknown_key = "ignored"

[[addon.commands]]
id = "subtitle_tools.shift_forward"
title = "Shift subtitles forward"
icon = "icons/forward.svg"

[[addon.menus]]
slot = "playlist_item.context_menu"
command = "subtitle_tools.shift_forward"
group = "subtitles"
order = 10

[[addon.keybindings]]
command = "subtitle_tools.shift_forward"
key = "Ctrl+Right"

[[addon.settings]]
key = "step_ms"
type = "integer"
default = 100
min = 10
max = 5000
label = "Shift step (ms)"

[[addon.settings]]
key = "scale"
type = "number"
default = 2
label = "Scale"

[[addon.settings]]
key = "enabled"
type = "boolean"
default = true
label = "Enabled"

[[addon.settings]]
key = "font"
type = "string"
default = "Sans"
label = "Font"

[[addon.panels]]
id = "subtitle_tools.overlay"
slot = "video_overlay"
qml = "qml/Overlay.qml"
interactive = true
)toml"));

    THEN("all of it is read")
    {
      REQUIRE(manifest.authors == std::vector<std::string>{"Someone"});
      REQUIRE(manifest.main == "src/main.lua");
      REQUIRE(manifest.dependencies.size() == 1);
      REQUIRE(manifest.dependencies[0].id == "libfoo");
      REQUIRE(manifest.optional_dependencies[0].id == "libbar");
      REQUIRE(manifest.conflicts[0].accepts(arude::script::addon_version{1, 0, 0}));
      REQUIRE(manifest.load_before == std::vector<std::string>{"player_ui"});
      REQUIRE(manifest.load_after == std::vector<std::string>{"themes"});
      REQUIRE(manifest.load_on_demand);
      REQUIRE(manifest.saved_variables == std::vector<std::string>{"SubtitleToolsDB"});
      REQUIRE(manifest.permissions.size() == 2);
      REQUIRE(manifest.commands[0].icon == "icons/forward.svg");
      REQUIRE(manifest.menus[0].group == "subtitles");
      REQUIRE(manifest.menus[0].order == 10);
      REQUIRE(manifest.keybindings[0].key == "Ctrl+Right");
      REQUIRE(manifest.settings.size() == 4);
      REQUIRE(std::get<std::int64_t>(manifest.settings[0].default_value) == 100);
      REQUIRE(manifest.settings[0].max == 5000.0);
      REQUIRE(std::get<double>(manifest.settings[1].default_value) == 2.0);
      REQUIRE(std::get<bool>(manifest.settings[2].default_value));
      REQUIRE(std::get<std::string>(manifest.settings[3].default_value) == "Sans");
      REQUIRE(manifest.panels[0].interactive);
    }
  }
}

SCENARIO("A manifest that breaks the rules is refused, saying why", "[script][addons]")
{
  THEN("text that is not a manifest is refused")
  {
    REQUIRE_FALSE(failure_of("not toml at all = = =").empty());
    REQUIRE_FALSE(failure_of("[other]\nversion = 1\n").empty());
    REQUIRE_FALSE(failure_of("[addon]\nversion = 1\nid = \"a\"\n").empty());
    REQUIRE_FALSE(
      failure_of("[addon]\nversion = 2\nid = \"a\"\nname = \"A\"\naddon_version = \"1\"\napi = 1\n").empty());
  }

  THEN("each broken field is named")
  {
    const auto [extra, expected] = GENERATE(
      std::pair{std::string_view{"main = \"../escape.lua\""}, std::string_view{"main"}},
      std::pair{std::string_view{"main = \"main.txt\""}, std::string_view{"ending in \".lua\""}},
      std::pair{std::string_view{"dependencies = [\"libfoo ~1\"]"}, std::string_view{"is not a requirement"}},
      std::pair{std::string_view{"dependencies = [\"Bad-Id\"]"}, std::string_view{"not an addon id"}},
      std::pair{std::string_view{"conflicts = [\"subtitle_tools\"]"}, std::string_view{"names the addon itself"}},
      std::pair{std::string_view{"load_after = [\"9lives\"]"}, std::string_view{"load_after"}},
      std::pair{std::string_view{"saved_variables = [\"a\", \"a\"]"}, std::string_view{"saved variable 'a'"}},
      std::pair{std::string_view{"saved_variables = [\"end\"]"}, std::string_view{"not a Lua name"}},
      std::pair{std::string_view{"permissions = [\"VFS\"]"}, std::string_view{"permission 'VFS'"}},
      std::pair{std::string_view{"permissions = [\"vfs..data\"]"}, std::string_view{"permission"}},
      std::pair{
        std::string_view{"[[addon.commands]]\nid = \"other.cmd\"\ntitle = \"T\""},
        std::string_view{"'subtitle_tools.'"}},
      std::pair{
        std::string_view{"[[addon.commands]]\nid = \"subtitle_tools.a\"\ntitle = \"T\"\n"
                         "[[addon.commands]]\nid = \"subtitle_tools.a\"\ntitle = \"T\""},
        std::string_view{"declared twice"}},
      std::pair{
        std::string_view{"[[addon.commands]]\nid = \"subtitle_tools.a\"\ntitle = \"\""}, std::string_view{"no title"}},
      std::pair{
        std::string_view{"[[addon.commands]]\nid = \"subtitle_tools.a\"\ntitle = \"T\"\nicon = \"C:/x.svg\""},
        std::string_view{"icon"}},
      std::pair{std::string_view{"[[addon.menus]]\nslot = \"\"\ncommand = \"x\""}, std::string_view{"menu entry"}},
      std::pair{std::string_view{"[[addon.keybindings]]\ncommand = \"x\"\nkey = \"\""}, std::string_view{"keybinding"}},
      std::pair{
        std::string_view{"[[addon.settings]]\nkey = \"n\"\ntype = \"integer\"\ndefault = 1.5\nlabel = \"N\""},
        std::string_view{"not of its type"}},
      std::pair{
        std::string_view{"[[addon.settings]]\nkey = \"n\"\ntype = \"boolean\"\ndefault = 1\nlabel = \"N\""},
        std::string_view{"not of its type"}},
      std::pair{
        std::string_view{"[[addon.settings]]\nkey = \"n\"\ntype = \"string\"\ndefault = 1\nlabel = \"N\""},
        std::string_view{"not of its type"}},
      std::pair{
        std::string_view{"[[addon.settings]]\nkey = \"n\"\ntype = \"number\"\ndefault = \"x\"\nlabel = \"N\""},
        std::string_view{"not of its type"}},
      std::pair{
        std::string_view{"[[addon.settings]]\nkey = \"n\"\ntype = \"integer\"\ndefault = 1\nmin = 5\nlabel = \"N\""},
        std::string_view{"outside its range"}},
      std::pair{
        std::string_view{"[[addon.settings]]\nkey = \"n\"\ntype = \"number\"\ndefault = 9.5\nmax = 5\nlabel = \"N\""},
        std::string_view{"outside its range"}},
      std::pair{
        std::string_view{
          "[[addon.settings]]\nkey = \"n\"\ntype = \"integer\"\ndefault = 1\nmin = 5\nmax = 2\nlabel = \"N\""},
        std::string_view{"min above its max"}},
      std::pair{
        std::string_view{"[[addon.settings]]\nkey = \"n\"\ntype = \"boolean\"\ndefault = true\nmin = 1\nlabel = \"N\""},
        std::string_view{"has a range"}},
      std::pair{
        std::string_view{"[[addon.settings]]\nkey = \"n\"\ntype = \"boolean\"\ndefault = true\nlabel = \"\""},
        std::string_view{"no label"}},
      std::pair{
        std::string_view{"[[addon.settings]]\nkey = \"n\"\ntype = \"boolean\"\ndefault = true\nlabel = \"N\"\n"
                         "[[addon.settings]]\nkey = \"n\"\ntype = \"boolean\"\ndefault = true\nlabel = \"N\""},
        std::string_view{"declared twice"}},
      std::pair{
        std::string_view{"[[addon.panels]]\nid = \"subtitle_tools.p\"\nslot = \"s\"\nqml = \"qml/P.lua\""},
        std::string_view{"ending in \".qml\""}},
      std::pair{
        std::string_view{"[[addon.panels]]\nid = \"subtitle_tools.p\"\nslot = \"\"\nqml = \"qml/P.qml\""},
        std::string_view{"no slot"}},
      std::pair{
        std::string_view{"[[addon.panels]]\nid = \"subtitle_tools.p\"\nslot = \"s\"\nqml = \"P.qml\"\n"
                         "[[addon.panels]]\nid = \"subtitle_tools.p\"\nslot = \"s\"\nqml = \"P.qml\""},
        std::string_view{"declared twice"}});
    const auto failure = failure_of(manifest_with(extra));
    REQUIRE(failure.contains("invalid manifest of 'subtitle_tools'"));
    REQUIRE(failure.contains(expected));
  }

  THEN("the required fields are checked too")
  {
    const auto with =
      [](const std::string_view id, const std::string_view name, const std::string_view version, const int api)
      -> std::string
    {
      return std::format(
        "[addon]\nversion = 1\nid = \"{}\"\nname = \"{}\"\naddon_version = \"{}\"\napi = {}\n", id, name, version, api);
    };
    REQUIRE(failure_of(with("Subtitle", "S", "1", 1)).contains("not an addon id"));
    REQUIRE(failure_of(with("", "S", "1", 1)).contains("not an addon id"));
    REQUIRE(failure_of(with(std::string(65, 'a'), "S", "1", 1)).contains("at most 64"));
    REQUIRE(failure_of(with("a", "", "1", 1)).contains("name is empty"));
    REQUIRE(failure_of(with("a", "A", "one", 1)).contains("addon_version 'one'"));
    REQUIRE(failure_of(with("a", "A", "1", 0)).contains("api must be"));
  }
}
