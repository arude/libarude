///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "script/addon/saved_variables.hpp"

#include "arude/config/document.hpp"

#include <lauxlib.h>
#include <lua.h>
#include <rfl/Generic.hpp>
#include <utf8/cpp17.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <optional>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace arude::script::detail
{

namespace
{

///
/// The single part of a file of saved variables.
///
struct saved_variables_file final
{
  static constexpr std::uint32_t version = 1; ///< The file's schema.
  rfl::Generic::Object values;                ///< By name.
};

///
/// \param state The state.
/// \param index Where a string is.
/// \return It.
///
auto string_at(lua_State& state, const int index) -> std::string
{
  auto size = std::size_t{0};
  const auto* const text = lua_tolstring(&state, index, &size);
  return std::string{text, size};
}

///
/// Reads values out of Lua, collecting what cannot be saved.
///
class value_reader final
{
public: // Methods
  ///
  /// \param state The state.
  /// \param index Where the value is.
  /// \param path Its name, for the problems.
  /// \param depth How many tables it is inside.
  /// \return It as data, or nothing if it cannot be saved.
  ///
  [[nodiscard]] auto read(lua_State& state, int index, const std::string& path, std::size_t depth)
    -> std::optional<rfl::Generic>;

  ///
  /// \return What was left out, and why.
  ///
  [[nodiscard]] auto take_problems() -> std::vector<std::string> { return std::move(problems_); }

private: // Methods
  ///
  /// \param state The state.
  /// \param index Where the table is.
  /// \param path Its name, for the problems.
  /// \param depth How many tables it is inside.
  /// \return It as an array or an object, or nothing if it cannot be saved.
  ///
  [[nodiscard]] auto read_table(lua_State& state, int index, const std::string& path, std::size_t depth)
    -> std::optional<rfl::Generic>;

  std::vector<std::string> problems_;
};

// Recursive, but never more than saved_depth_limit tables deep.
// NOLINTBEGIN(misc-no-recursion)

///
///
auto value_reader::read(lua_State& state, const int index, const std::string& path, const std::size_t depth)
  -> std::optional<rfl::Generic>
{
  switch(lua_type(&state, index))
  {
  case LUA_TBOOLEAN: return rfl::Generic{lua_toboolean(&state, index) != 0};
  case LUA_TNUMBER:
    if(lua_isinteger(&state, index) != 0)
    {
      return rfl::Generic{static_cast<std::int64_t>(lua_tointeger(&state, index))};
    }
    return rfl::Generic{static_cast<double>(lua_tonumber(&state, index))};
  case LUA_TSTRING:
  {
    auto text = string_at(state, index);
    if(!utf8::is_valid(std::string_view{text}))
    {
      problems_.push_back(std::format("{}: a string that is not UTF-8 cannot be saved", path));
      return std::nullopt;
    }
    return rfl::Generic{std::move(text)};
  }
  case LUA_TTABLE: return read_table(state, index, path, depth);
  default:
    problems_.push_back(std::format("{}: a {} cannot be saved", path, luaL_typename(&state, index)));
    return std::nullopt;
  }
}

///
///
auto value_reader::read_table(lua_State& state, const int index, const std::string& path, const std::size_t depth)
  -> std::optional<rfl::Generic>
{
  if(depth >= saved_depth_limit)
  {
    problems_.push_back(std::format("{}: tables nested more than {} deep cannot be saved", path, saved_depth_limit));
    return std::nullopt;
  }
  const auto table = lua_absindex(&state, index);
  luaL_checkstack(&state, 3, "saved variables nest too deep");

  // A sequence has n keys, each an integer from 1 to n; anything else must
  // have only string keys.
  const auto length = static_cast<lua_Integer>(lua_rawlen(&state, table));
  auto count = lua_Integer{0};
  auto in_sequence = lua_Integer{0};
  auto strings = lua_Integer{0};
  lua_pushnil(&state);
  while(lua_next(&state, table) != 0)
  {
    ++count;
    if(lua_type(&state, -2) == LUA_TSTRING)
    {
      ++strings;
    }
    else if(lua_isinteger(&state, -2) != 0 && lua_tointeger(&state, -2) >= 1 && lua_tointeger(&state, -2) <= length)
    {
      ++in_sequence;
    }
    lua_pop(&state, 1);
  }

  if(count > 0 && in_sequence == count)
  {
    auto array = rfl::Generic::Array{};
    for(auto key = lua_Integer{1}; key <= length; ++key)
    {
      lua_rawgeti(&state, table, key);
      if(auto value = read(state, -1, std::format("{}[{}]", path, key), depth + 1))
      {
        array.push_back(std::move(*value));
      }
      lua_pop(&state, 1);
    }
    return rfl::Generic{std::move(array)};
  }
  if(strings != count)
  {
    problems_.push_back(
      std::format("{}: a table with keys other than strings, which is not a sequence, cannot be saved", path));
    return std::nullopt;
  }
  auto object = rfl::Generic::Object{};
  lua_pushnil(&state);
  while(lua_next(&state, table) != 0)
  {
    auto key = string_at(state, -2);
    if(!utf8::is_valid(std::string_view{key}))
    {
      problems_.push_back(std::format("{}: a key that is not UTF-8 cannot be saved", path));
    }
    else if(auto value = read(state, -1, std::format("{}.{}", path, key), depth + 1))
    {
      object.insert(std::move(key), std::move(*value));
    }
    lua_pop(&state, 1);
  }
  return rfl::Generic{std::move(object)};
}

///
/// Pushes a value onto the stack as Lua sees it: null as nil.
/// \param state The state.
/// \param value The value.
///
auto push_value(lua_State& state, const rfl::Generic& value) -> void
{
  luaL_checkstack(&state, 3, "saved variables nest too deep");
  const auto& variant = value.get();
  if(const auto* const flag = std::get_if<bool>(&variant))
  {
    lua_pushboolean(&state, *flag ? 1 : 0);
  }
  else if(const auto* const integer = std::get_if<std::int64_t>(&variant))
  {
    lua_pushinteger(&state, static_cast<lua_Integer>(*integer));
  }
  else if(const auto* const number = std::get_if<double>(&variant))
  {
    lua_pushnumber(&state, static_cast<lua_Number>(*number));
  }
  else if(const auto* const text = std::get_if<std::string>(&variant))
  {
    lua_pushlstring(&state, text->data(), text->size());
  }
  else if(const auto* const object = std::get_if<rfl::Generic::Object>(&variant))
  {
    lua_createtable(&state, 0, static_cast<int>(object->size()));
    for(const auto& [key, field] : *object)
    {
      lua_pushlstring(&state, key.data(), key.size());
      push_value(state, field);
      lua_rawset(&state, -3);
    }
  }
  else if(const auto* const array = std::get_if<rfl::Generic::Array>(&variant))
  {
    lua_createtable(&state, static_cast<int>(array->size()), 0);
    auto key = lua_Integer{0};
    for(const auto& element : *array)
    {
      push_value(state, element);
      lua_rawseti(&state, -2, ++key);
    }
  }
  else
  {
    lua_pushnil(&state);
  }
}

// NOLINTEND(misc-no-recursion)

} // namespace

///
///
auto read_saved_variables(lua_State& state, const int environment, const std::span<const std::string> names)
  -> saved_values
{
  const auto table = lua_absindex(&state, environment);
  auto reader = value_reader{};
  auto saved = saved_values{};
  for(const auto& name : names)
  {
    lua_pushlstring(&state, name.data(), name.size());
    lua_rawget(&state, table);
    if(!lua_isnil(&state, -1))
    {
      if(auto value = reader.read(state, -1, name, 0))
      {
        saved.values.insert(name, std::move(*value));
      }
    }
    lua_pop(&state, 1);
  }
  saved.problems = reader.take_problems();
  return saved;
}

///
///
auto write_saved_variables(
  lua_State& state, const int environment, const rfl::Generic::Object& values, const std::span<const std::string> names)
  -> void
{
  const auto table = lua_absindex(&state, environment);
  for(const auto& [name, value] : values)
  {
    if(std::ranges::find(names, name) != names.end())
    {
      lua_pushlstring(&state, name.data(), name.size());
      push_value(state, value);
      lua_rawset(&state, table);
    }
  }
}

///
///
auto load_saved_variables(const std::filesystem::path& file, const std::source_location loc) -> rfl::Generic::Object
{
  if(!std::filesystem::exists(file))
  {
    return {};
  }
  const auto document = config::document::load(file, config::if_missing::fail, config::part_mode::single, loc);
  return document.get_or_default<saved_variables_file>(loc).values;
}

///
///
auto store_saved_variables(
  const std::filesystem::path& file, const rfl::Generic::Object& values, const std::source_location loc) -> void
{
  std::filesystem::create_directories(file.parent_path());
  auto document = config::document{config::file_format::toml, config::part_mode::single};
  document.set(saved_variables_file{.values = values}, loc);
  document.save(file, loc);
}

} // namespace arude::script::detail
