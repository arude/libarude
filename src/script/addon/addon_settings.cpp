///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "script/addon/addon_settings.hpp"

#include "arude/script/addon/addon_manifest.hpp"

#include <lua.h>
#include <rfl/Generic.hpp>

#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace arude::script::detail
{

///
///
auto typed_setting_value(const addon_setting_type type, const rfl::Generic& value)
  -> std::optional<addon_setting_value_t>
{
  switch(type)
  {
  case addon_setting_type::boolean:
    if(const auto read = value.to_bool(); read)
    {
      return *read;
    }
    break;
  case addon_setting_type::integer:
    if(const auto read = value.to_int64(); read)
    {
      return *read;
    }
    break;
  case addon_setting_type::number:
    if(const auto read = value.to_double(); read)
    {
      return *read;
    }
    break;
  case addon_setting_type::string:
    if(auto read = value.to_string(); read)
    {
      return std::move(*read);
    }
    break;
  }
  return std::nullopt;
}

///
///
auto in_setting_range(const addon_setting& setting, const addon_setting_value_t& value) -> bool
{
  auto number = 0.0;
  if(const auto* const integer = std::get_if<std::int64_t>(&value))
  {
    number = static_cast<double>(*integer);
  }
  else if(const auto* const real = std::get_if<double>(&value))
  {
    number = *real;
  }
  else
  {
    return true;
  }
  return (!setting.min || number >= *setting.min) && (!setting.max || number <= *setting.max);
}

///
///
auto fit_setting_value(const addon_setting& setting, const rfl::Generic& value) -> std::optional<addon_setting_value_t>
{
  auto typed = typed_setting_value(setting.type, value);
  if(typed && !in_setting_range(setting, *typed))
  {
    typed.reset();
  }
  return typed;
}

///
///
auto setting_to_generic(const addon_setting_value_t& value) -> rfl::Generic
{
  return std::visit([](const auto& alternative) -> rfl::Generic { return rfl::Generic{alternative}; }, value);
}

///
///
auto settings_from(
  const std::span<const addon_setting> declared, const rfl::Generic::Object& stored, std::vector<std::string>& problems)
  -> setting_values_t
{
  auto values = setting_values_t{};
  for(const auto& setting : declared)
  {
    auto value = setting.default_value;
    if(const auto found = stored.get(setting.key); found)
    {
      if(auto fitted = fit_setting_value(setting, *found))
      {
        value = std::move(*fitted);
      }
      else
      {
        problems.push_back(
          std::format("setting '{}' was stored with a value not of its type or outside its range", setting.key));
      }
    }
    values.insert_or_assign(setting.key, std::move(value));
  }
  return values;
}

///
///
auto settings_to_object(const setting_values_t& values) -> rfl::Generic::Object
{
  auto object = rfl::Generic::Object{};
  for(const auto& [key, value] : values)
  {
    object.insert(key, setting_to_generic(value));
  }
  return object;
}

///
///
auto push_setting_value(lua_State& state, const addon_setting_value_t& value) -> void
{
  if(const auto* const flag = std::get_if<bool>(&value))
  {
    lua_pushboolean(&state, *flag ? 1 : 0);
  }
  else if(const auto* const integer = std::get_if<std::int64_t>(&value))
  {
    lua_pushinteger(&state, static_cast<lua_Integer>(*integer));
  }
  else if(const auto* const real = std::get_if<double>(&value))
  {
    lua_pushnumber(&state, static_cast<lua_Number>(*real));
  }
  else
  {
    const auto& text = std::get<std::string>(value);
    lua_pushlstring(&state, text.data(), text.size());
  }
}

///
///
auto push_settings(lua_State& state, const setting_values_t& values) -> void
{
  lua_createtable(&state, 0, static_cast<int>(values.size()));
  for(const auto& [key, value] : values)
  {
    lua_pushlstring(&state, key.data(), key.size());
    push_setting_value(state, value);
    lua_rawset(&state, -3);
  }
}

} // namespace arude::script::detail
