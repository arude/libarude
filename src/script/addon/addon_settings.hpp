///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The values of addons' settings: checking one against what the manifest
/// declares, reading and writing them as data, and handing them to Lua.
///
#pragma once

#include "arude/script/addon/addon_manifest.hpp"

#include <lua.h>
#include <rfl/Generic.hpp>

#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace arude::script::detail
{

///
/// An addon's settings, by key.
///
using setting_values_t = std::map<std::string, addon_setting_value_t, std::less<>>;

///
/// \param type A setting's type.
/// \param value A value.
/// \return The value as the type's alternative, or nothing if it is not of
///         the type. An integer is a number too, if a double holds it exactly.
///
[[nodiscard]] auto typed_setting_value(addon_setting_type type, const rfl::Generic& value)
  -> std::optional<addon_setting_value_t>;

///
/// \param setting A setting.
/// \param value A value of its type.
/// \return Whether the value lies in its range; a value that is not a number
///         always does.
///
[[nodiscard]] auto in_setting_range(const addon_setting& setting, const addon_setting_value_t& value) -> bool;

///
/// \param setting A setting.
/// \param value A value.
/// \return It as the setting holds it, or nothing if it is not of its type or
///         lies outside its range.
///
[[nodiscard]] auto fit_setting_value(const addon_setting& setting, const rfl::Generic& value)
  -> std::optional<addon_setting_value_t>;

///
/// \param value A setting's value.
/// \return It as data.
///
[[nodiscard]] auto setting_to_generic(const addon_setting_value_t& value) -> rfl::Generic;

///
/// Takes the values stored for each setting an addon declares, and its
/// default for one with none, or with one that does not fit.
/// \param declared The settings.
/// \param stored What was stored, by key; keys not declared are passed over.
/// \param problems Gains a line for each stored value that did not fit.
/// \return The values.
///
[[nodiscard]] auto settings_from(
  std::span<const addon_setting> declared, const rfl::Generic::Object& stored, std::vector<std::string>& problems)
  -> setting_values_t;

///
/// \param values An addon's settings.
/// \return Them as data, to be stored.
///
[[nodiscard]] auto settings_to_object(const setting_values_t& values) -> rfl::Generic::Object;

///
/// Pushes a setting's value.
/// \param state The state.
/// \param value The value.
///
auto push_setting_value(lua_State& state, const addon_setting_value_t& value) -> void;

///
/// Pushes a table of an addon's settings, by key.
/// \param state The state.
/// \param values The settings.
///
auto push_settings(lua_State& state, const setting_values_t& values) -> void;

} // namespace arude::script::detail
