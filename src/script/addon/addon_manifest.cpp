///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "arude/script/addon/addon_manifest.hpp"

#include "arude/config/document.hpp"
#include "arude/exception_report.hpp"
#include "arude/script/addon/addon_version.hpp"
#include "arude/script/detail/binding.hpp"
#include "arude/script/script_error.hpp"
#include "arude/script/vfs.hpp"

#include <rfl/Generic.hpp>
#include <rfl/Rename.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <set>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace arude::script
{

namespace
{

// The manifest as the file holds it, read through arude::config: fields a
// manifest may leave out are optional here, and get their defaults below.

///
/// \see addon_command
///
struct raw_command final
{
  std::string id;
  std::string title;
  std::optional<std::string> icon;
};

///
/// \see addon_menu_entry
///
struct raw_menu_entry final
{
  std::string slot;
  std::string command;
  std::optional<std::string> group;
  std::optional<std::int32_t> order;
};

///
/// \see addon_keybinding
///
struct raw_keybinding final
{
  std::string command;
  std::string key;
};

///
/// \see addon_setting
///
struct raw_setting final
{
  std::string key;
  addon_setting_type type = addon_setting_type::boolean;
  rfl::Rename<"default", rfl::Generic> default_value;
  std::optional<double> min;
  std::optional<double> max;
  std::string label;
};

///
/// \see addon_panel
///
struct raw_panel final
{
  std::string id;
  std::string slot;
  std::string qml;
  std::optional<bool> interactive;
};

///
/// The [addon] table.
///
struct raw_manifest final
{
  static constexpr auto version = std::uint32_t{1};

  std::string id;
  std::string name;
  std::string addon_version;
  std::uint32_t api = 0;
  std::optional<std::vector<std::string>> authors;
  std::optional<std::string> main;
  std::optional<std::vector<std::string>> dependencies;
  std::optional<std::vector<std::string>> optional_dependencies;
  std::optional<std::vector<std::string>> conflicts;
  std::optional<std::vector<std::string>> load_before;
  std::optional<std::vector<std::string>> load_after;
  std::optional<bool> load_on_demand;
  std::optional<std::vector<std::string>> saved_variables;
  std::optional<std::vector<std::string>> permissions;
  std::optional<std::vector<raw_command>> commands;
  std::optional<std::vector<raw_menu_entry>> menus;
  std::optional<std::vector<raw_keybinding>> keybindings;
  std::optional<std::vector<raw_setting>> settings;
  std::optional<std::vector<raw_panel>> panels;
};

///
/// The longest an addon id may be.
///
inline constexpr auto longest_id = std::size_t{64};

///
/// Reads a manifest and checks it, collecting where it went wrong.
///
class manifest_reader final
{
public:
  ///
  /// Ctor.
  /// \param loc The caller of parse_addon_manifest(), reported by an exception.
  ///
  explicit manifest_reader(std::source_location loc);

  ///
  /// \param raw The [addon] table.
  /// \return The checked manifest.
  /// \throws exception_t script_error::invalid_manifest at the first problem.
  ///
  [[nodiscard]] auto read(raw_manifest raw) -> addon_manifest;

private:
  ///
  /// Reads the saved variables and permissions.
  /// \param raw The [addon] table, which loses them.
  /// \param manifest Where they go.
  /// \throws exception_t If one is not a name of its kind.
  ///
  auto read_names(raw_manifest& raw, addon_manifest& manifest) const -> void;

  ///
  /// Reads the commands, menu entries and keybindings.
  /// \param raw The [addon] table, which loses them.
  /// \param manifest Where they go.
  /// \throws exception_t If one breaks the rules.
  ///
  auto read_commands(raw_manifest& raw, addon_manifest& manifest) const -> void;

  ///
  /// Reads the settings and panels.
  /// \param raw The [addon] table, which loses them.
  /// \param manifest Where they go.
  /// \throws exception_t If one breaks the rules.
  ///
  auto read_settings_and_panels(raw_manifest& raw, addon_manifest& manifest) const -> void;

  ///
  /// \param problem What is wrong.
  /// \throws exception_t script_error::invalid_manifest, always.
  ///
  [[noreturn]] auto fail(const std::string& problem) const -> void;

  ///
  /// \param what What the id is, for the message.
  /// \param id An id.
  /// \throws exception_t If it is not a valid addon id.
  ///
  auto check_id(std::string_view what, std::string_view id) const -> void;

  ///
  /// \param what What the path is, for the message.
  /// \param path A path among the addon's files.
  /// \param extension What it must end in; empty for anything.
  /// \throws exception_t If it is not one.
  ///
  auto check_path(std::string_view what, std::string_view path, std::string_view extension) const -> void;

  ///
  /// \param what The field, for the message.
  /// \param texts The requirements as written.
  /// \return Them, read.
  /// \throws exception_t If one does not parse, names a bad id, or names the addon.
  ///
  [[nodiscard]] auto read_requirements(std::string_view what, const std::vector<std::string>& texts) const
    -> std::vector<addon_requirement>;

  ///
  /// \param what The field, for the message.
  /// \param id A contribution's id.
  /// \throws exception_t If it does not start with the addon's id and a dot.
  ///
  auto check_contribution_id(std::string_view what, std::string_view id) const -> void;

  ///
  /// \param raw A setting as written.
  /// \return It, read.
  /// \throws exception_t If its default does not have its type, or lies outside its range.
  ///
  [[nodiscard]] auto read_setting(raw_setting raw) const -> addon_setting;

  std::source_location loc_;
  std::string id_;
};

///
///
manifest_reader::manifest_reader(const std::source_location loc)
  : loc_{loc}
{
}

///
///
auto manifest_reader::read(raw_manifest raw) -> addon_manifest
{
  check_id("the id", raw.id);
  id_ = raw.id;
  auto manifest = addon_manifest{};
  manifest.id = std::move(raw.id);
  if(raw.name.empty())
  {
    fail("its name is empty");
  }
  manifest.name = std::move(raw.name);
  const auto version = parse_addon_version(raw.addon_version);
  if(!version)
  {
    fail(std::format("addon_version '{}' is not a version, such as \"1.2.0\"", raw.addon_version));
  }
  manifest.version = *version;
  if(raw.api == 0)
  {
    fail("api must be a level from 1");
  }
  manifest.api = raw.api;
  manifest.authors = std::move(raw.authors).value_or(std::vector<std::string>{});
  if(raw.main)
  {
    manifest.main = std::move(*raw.main);
  }
  check_path("main", manifest.main, ".lua");

  manifest.dependencies = read_requirements("dependencies", raw.dependencies.value_or(std::vector<std::string>{}));
  manifest.optional_dependencies =
    read_requirements("optional_dependencies", raw.optional_dependencies.value_or(std::vector<std::string>{}));
  manifest.conflicts = read_requirements("conflicts", raw.conflicts.value_or(std::vector<std::string>{}));
  manifest.load_before = std::move(raw.load_before).value_or(std::vector<std::string>{});
  manifest.load_after = std::move(raw.load_after).value_or(std::vector<std::string>{});
  for(const auto& id : manifest.load_before)
  {
    check_id("an id in load_before", id);
  }
  for(const auto& id : manifest.load_after)
  {
    check_id("an id in load_after", id);
  }
  manifest.load_on_demand = raw.load_on_demand.value_or(false);
  read_names(raw, manifest);
  read_commands(raw, manifest);
  read_settings_and_panels(raw, manifest);
  return manifest;
}

///
///
auto manifest_reader::read_names(raw_manifest& raw, addon_manifest& manifest) const -> void
{
  manifest.saved_variables = std::move(raw.saved_variables).value_or(std::vector<std::string>{});
  auto seen = std::set<std::string_view>{};
  for(const auto& name : manifest.saved_variables)
  {
    if(!detail::is_valid_name(name) || !seen.insert(name).second)
    {
      fail(std::format("saved variable '{}' is not a Lua name, or is given twice", name));
    }
  }
  manifest.permissions = std::move(raw.permissions).value_or(std::vector<std::string>{});
  for(const auto& permission : manifest.permissions)
  {
    const auto valid =
      !permission.empty() &&
      !permission.starts_with('.') &&
      !permission.ends_with('.') &&
      !permission.contains("..") &&
      std::ranges::all_of(
        permission, [](const char c) -> bool { return (c >= 'a' && c <= 'z') || c == '_' || c == '.'; });
    if(!valid)
    {
      fail(std::format("permission '{}' is not a permission's name, such as \"vfs.data\"", permission));
    }
  }
}

///
///
auto manifest_reader::read_commands(raw_manifest& raw, addon_manifest& manifest) const -> void
{
  auto command_ids = std::set<std::string>{};
  for(auto& command : std::move(raw.commands).value_or(std::vector<raw_command>{}))
  {
    check_contribution_id("a command's id", command.id);
    if(!command_ids.insert(command.id).second)
    {
      fail(std::format("command '{}' is declared twice", command.id));
    }
    if(command.title.empty())
    {
      fail(std::format("command '{}' has no title", command.id));
    }
    if(command.icon)
    {
      check_path("a command's icon", *command.icon, {});
    }
    manifest.commands.push_back(
      addon_command{.id = std::move(command.id), .title = std::move(command.title), .icon = std::move(command.icon)});
  }
  for(auto& menu : std::move(raw.menus).value_or(std::vector<raw_menu_entry>{}))
  {
    if(menu.slot.empty() || menu.command.empty())
    {
      fail("a menu entry needs a slot and a command");
    }
    manifest.menus.push_back(
      addon_menu_entry{
        .slot = std::move(menu.slot),
        .command = std::move(menu.command),
        .group = std::move(menu.group).value_or(std::string{}),
        .order = menu.order.value_or(0),
      });
  }
  for(auto& binding : std::move(raw.keybindings).value_or(std::vector<raw_keybinding>{}))
  {
    if(binding.command.empty() || binding.key.empty())
    {
      fail("a keybinding needs a command and a key");
    }
    manifest.keybindings.push_back(
      addon_keybinding{.command = std::move(binding.command), .key = std::move(binding.key)});
  }
}

///
///
auto manifest_reader::read_settings_and_panels(raw_manifest& raw, addon_manifest& manifest) const -> void
{
  auto setting_keys = std::set<std::string>{};
  for(auto& setting : std::move(raw.settings).value_or(std::vector<raw_setting>{}))
  {
    if(!detail::is_valid_name(setting.key) || !setting_keys.insert(setting.key).second)
    {
      fail(std::format("setting '{}' is not a Lua name, or is declared twice", setting.key));
    }
    manifest.settings.push_back(read_setting(std::move(setting)));
  }
  auto panel_ids = std::set<std::string>{};
  for(auto& panel : std::move(raw.panels).value_or(std::vector<raw_panel>{}))
  {
    check_contribution_id("a panel's id", panel.id);
    if(!panel_ids.insert(panel.id).second)
    {
      fail(std::format("panel '{}' is declared twice", panel.id));
    }
    if(panel.slot.empty())
    {
      fail(std::format("panel '{}' has no slot", panel.id));
    }
    check_path("a panel's qml", panel.qml, ".qml");
    manifest.panels.push_back(
      addon_panel{
        .id = std::move(panel.id),
        .slot = std::move(panel.slot),
        .qml = std::move(panel.qml),
        .interactive = panel.interactive.value_or(false),
      });
  }
}

///
///
auto manifest_reader::fail(const std::string& problem) const -> void
{
  throw exception_t{
    id_.empty() ? std::format("invalid manifest: {}", problem)
                : std::format("invalid manifest of '{}': {}", id_, problem),
    script_error::invalid_manifest,
    loc_};
}

///
///
auto manifest_reader::check_id(const std::string_view what, const std::string_view id) const -> void
{
  const auto valid =
    !id.empty() &&
    id.size() <= longest_id &&
    id.front() >= 'a' &&
    id.front() <= 'z' &&
    std::ranges::all_of(
      id, [](const char c) -> bool { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; });
  if(!valid)
  {
    fail(
      std::format(
        "{} '{}' is not an addon id: lower-case letters, digits and _, starting with a letter, at most {} long",
        what,
        id,
        longest_id));
  }
}

///
///
auto manifest_reader::check_path(
  const std::string_view what, const std::string_view path, const std::string_view extension) const -> void
{
  if(!vfs::is_valid_path(std::format("addon:/{}", path)) ||
     path.empty() ||
     path.ends_with('/') ||
     !path.ends_with(extension))
  {
    fail(
      std::format(
        "{} '{}' is not a file among the addon's files{}",
        what,
        path,
        extension.empty() ? std::string{} : std::format(", ending in \"{}\"", extension)));
  }
}

///
///
auto manifest_reader::read_requirements(const std::string_view what, const std::vector<std::string>& texts) const
  -> std::vector<addon_requirement>
{
  auto requirements = std::vector<addon_requirement>{};
  for(const auto& text : texts)
  {
    auto requirement = parse_addon_requirement(text);
    if(!requirement)
    {
      fail(std::format("'{}' in {} is not a requirement, such as \"libfoo >=1.0, <2.0\"", text, what));
    }
    check_id(std::format("an id in {}", what), requirement->id);
    if(requirement->id == id_)
    {
      fail(std::format("{} names the addon itself", what));
    }
    requirements.push_back(std::move(*requirement));
  }
  return requirements;
}

///
///
auto manifest_reader::check_contribution_id(const std::string_view what, const std::string_view id) const -> void
{
  const auto prefix = std::format("{}.", id_);
  if(!id.starts_with(prefix) || !detail::is_valid_name(id.substr(prefix.size())))
  {
    fail(std::format("{} '{}' is not '{}' followed by a Lua name", what, id, prefix));
  }
}

///
///
auto manifest_reader::read_setting(raw_setting raw) const -> addon_setting
{
  auto setting = addon_setting{
    .key = std::move(raw.key), .type = raw.type, .min = raw.min, .max = raw.max, .label = std::move(raw.label)};
  const auto& value = raw.default_value.value();
  const auto numeric = setting.type == addon_setting_type::integer || setting.type == addon_setting_type::number;
  if(!numeric && (setting.min || setting.max))
  {
    fail(std::format("setting '{}' has a range, which only integer and number settings take", setting.key));
  }
  if(setting.min && setting.max && *setting.min > *setting.max)
  {
    fail(std::format("setting '{}' has a min above its max", setting.key));
  }
  if(setting.label.empty())
  {
    fail(std::format("setting '{}' has no label", setting.key));
  }
  auto in_range = true;
  const auto check_range = [&setting, &in_range](const double number) -> void
  { in_range = (!setting.min || number >= *setting.min) && (!setting.max || number <= *setting.max); };
  auto typed = false;
  switch(setting.type)
  {
  case addon_setting_type::boolean:
    if(const auto read = value.to_bool(); read)
    {
      setting.default_value = *read;
      typed = true;
    }
    break;
  case addon_setting_type::integer:
    if(const auto read = value.to_int64(); read)
    {
      setting.default_value = *read;
      check_range(static_cast<double>(*read));
      typed = true;
    }
    break;
  case addon_setting_type::number:
    if(const auto read = value.to_double(); read)
    {
      setting.default_value = *read;
      check_range(*read);
      typed = true;
    }
    break;
  case addon_setting_type::string:
    if(auto read = value.to_string(); read)
    {
      setting.default_value = std::move(*read);
      typed = true;
    }
    break;
  }
  if(!typed)
  {
    fail(std::format("setting '{}' has a default that is not of its type", setting.key));
  }
  if(!in_range)
  {
    fail(std::format("setting '{}' has a default outside its range", setting.key));
  }
  return setting;
}

} // namespace

///
///
auto parse_addon_manifest(const std::string_view text, const std::source_location loc) -> addon_manifest
{
  auto raw = raw_manifest{};
  try
  {
    raw = config::document::parse(text, config::file_format::toml).get<raw_manifest>("addon");
  }
  catch(...)
  {
    throw exception_t{std::format("invalid manifest: {}", exception_report()), script_error::invalid_manifest, loc};
  }
  return manifest_reader{loc}.read(std::move(raw));
}

} // namespace arude::script
