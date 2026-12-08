///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::script::addon_manifest, what an addon's addon.toml says, with the
/// contributions it holds: addon_command, addon_menu_entry,
/// addon_keybinding, addon_setting and addon_panel; and
/// parse_addon_manifest(), which reads and checks one.
///
#pragma once

#include "arude/script/addon/addon_version.hpp"

#include <cstdint>
#include <optional>
#include <source_location>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace arude::script
{

///
/// A command an addon contributes, which menus, keybindings and the command
/// palette refer to, and which the addon implements in Lua.
///
struct addon_command final
{
  std::string id;                  ///< "<addon id>.<name>".
  std::string title;               ///< Shown to the user.
  std::optional<std::string> icon; ///< A path among the addon's files.
};

///
/// An entry an addon puts in a menu or the control bar.
///
struct addon_menu_entry final
{
  std::string slot;       ///< Where: a slot the application names.
  std::string command;    ///< What it runs.
  std::string group;      ///< Entries of a group are shown together; may be empty.
  std::int32_t order = 0; ///< Lower first, within the group.
};

///
/// A key an addon binds to a command; the user can change it.
///
struct addon_keybinding final
{
  std::string command; ///< What the key runs.
  std::string key;     ///< As in "Ctrl+Right".
};

///
/// The types a setting can have.
///
enum class addon_setting_type : std::uint8_t
{
  boolean, ///< true or false.
  integer, ///< A whole number.
  number,  ///< Any number.
  string   ///< Text.
};

///
/// A setting's value, of the alternative its type names.
///
using addon_setting_value_t = std::variant<bool, std::int64_t, double, std::string>;

///
/// A setting an addon declares. The application generates its page, and
/// scripts read it as `addon.settings.` followed by its key.
///
struct addon_setting final
{
  std::string key;                                       ///< A Lua name.
  addon_setting_type type = addon_setting_type::boolean; ///< What it holds.
  addon_setting_value_t default_value;                   ///< Of type's alternative.
  std::optional<double> min;                             ///< For integer and number only.
  std::optional<double> max;                             ///< For integer and number only.
  std::string label;                                     ///< Shown to the user.
};

///
/// QML an addon places into a slot of the application.
///
struct addon_panel final
{
  std::string id;           ///< "<addon id>.<name>".
  std::string slot;         ///< Where: a slot the application names.
  std::string qml;          ///< A path among the addon's files, ending in ".qml".
  bool interactive = false; ///< Whether it takes input; an overlay lets it pass otherwise.
};

///
/// What an addon's manifest says, checked as parse_addon_manifest() says.
/// Contributions refer to slots the application names, which the manifest
/// cannot check; the host does.
///
struct addon_manifest final
{
  std::string id;                                       ///< Lower-case letters, digits and "_", starting with a letter.
  std::string name;                                     ///< Shown to the user.
  addon_version version;                                ///< The addon's own version.
  std::uint32_t api = 0;                                ///< The host API level it was written for.
  std::vector<std::string> authors;                     ///< May be empty.
  std::string main = "main.lua";                        ///< The entry file, among the addon's files.
  std::vector<addon_requirement> dependencies;          ///< Loaded first; the addon fails without them.
  std::vector<addon_requirement> optional_dependencies; ///< Loaded first if present.
  std::vector<addon_requirement> conflicts;             ///< Addons it cannot be loaded with.
  std::vector<std::string> load_before;                 ///< Ids it loads before, if present.
  std::vector<std::string> load_after;                  ///< Ids it loads after, if present.
  bool load_on_demand = false;                          ///< Loaded when first needed, not at start.
  std::vector<std::string> saved_variables;             ///< Global names kept between runs.
  std::vector<std::string> permissions;                 ///< What it asks to be allowed, as in "vfs.data".
  std::vector<addon_command> commands;                  ///< Commands it contributes.
  std::vector<addon_menu_entry> menus;                  ///< Menu and control-bar entries.
  std::vector<addon_keybinding> keybindings;            ///< Keys bound to commands.
  std::vector<addon_setting> settings;                  ///< Its settings.
  std::vector<addon_panel> panels;                      ///< QML it places.
};

///
/// Reads an addon's manifest from the text of its addon.toml, and checks it:
/// the schema version is 1; the id, versions and requirements are well
/// formed, and no requirement names the addon itself; the entry file, icons
/// and QML are paths among the addon's files; saved variables and setting
/// keys are distinct Lua names; command and panel ids start with the
/// addon's id; and settings' defaults have their type and lie in their range.
/// Keys the schema does not know are ignored.
/// \param text The manifest, in TOML, with its fields in an [addon] table.
/// \param loc The caller, reported by an exception.
/// \return The manifest.
/// \throws exception_t script_error::invalid_manifest naming the first
///         problem found.
///
[[nodiscard]] auto parse_addon_manifest(
  std::string_view text, std::source_location loc = std::source_location::current()) -> addon_manifest;

} // namespace arude::script
