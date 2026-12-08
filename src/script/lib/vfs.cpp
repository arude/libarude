///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The C++ half of arude.vfs: functions over a files box, which the
/// embedded vfs.lua wraps and documents.
///
#include "arude/script/vfs.hpp"
#include "arude/enum.hpp"
#include "arude/script/detail/binding.hpp"
#include "arude/script/script_error.hpp"
#include "arude/script/vfs_backend.hpp"
#include "script/detail/files_box.hpp"
#include "script/lib/base_library.hpp"

#include <lauxlib.h>
#include <lua.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <expected>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace arude::script::detail
{

namespace
{

///
/// \param state The calling state.
/// \param index Where a string argument is.
/// \return It; raises a Lua error if it is not a string.
///
auto string_argument(lua_State& state, const int index) -> std::string_view
{
  auto size = std::size_t{0};
  const auto* const text = luaL_checklstring(&state, index, &size);
  return std::string_view{text, size};
}

///
/// Pushes nil and an error object for a failure.
/// \param state The calling state.
/// \param path The path it was about.
/// \param error What went wrong.
/// \return 2: the results.
///
auto push_failure(lua_State& state, const std::string_view path, const script_error error) -> int
{
  auto message = std::string{enum_name(error)};
  std::ranges::replace(message, '_', ' ');
  lua_pushnil(&state);
  push_error(state, enum_name(error), std::format("{}: {}", path, message));
  return 2;
}

///
/// Pushes nil and the message for a path scripts cannot use, which the
/// wrapper raises.
/// \param state The calling state.
/// \param path The path.
/// \return 2: the results.
///
auto push_unusable(lua_State& state, const std::string_view path) -> int
{
  lua_pushnil(&state);
  const auto message = std::format("'{}' is not a path on a mount scripts can reach", path);
  lua_pushlstring(&state, message.data(), message.size());
  return 2;
}

///
/// Pushes true, for a call with nothing else to say.
/// \param state The calling state.
/// \return 1: the result.
///
auto push_true(lua_State& state) -> int
{
  lua_pushboolean(&state, 1);
  return 1;
}

///
/// Runs one vfs call and pushes its results. The exception for an unusable
/// path is caught before anything is pushed, so no Lua error is raised while
/// it is being handled.
/// \param state The calling state.
/// \param path The path.
/// \param call What to do with the files; returns a std::expected.
/// \param push Pushes what the call found, given the state and, unless the
///        call returns std::expected<void>, the value; returns how many
///        results it pushed.
/// \return How many results there are.
///
auto run(lua_State& state, const std::string_view path, const auto& call, const auto& push) -> int
{
  const auto& files = files_in_box(state, lua_upvalueindex(1));
  auto outcome = std::optional<decltype(call(files))>{};
  try
  {
    outcome.emplace(call(files));
  }
  catch(const exception_t&)
  {
    return push_unusable(state, path);
  }
  if(!*outcome)
  {
    return push_failure(state, path, outcome->error());
  }
  if constexpr(std::is_void_v<typename decltype(call(files))::value_type>)
  {
    return push(state);
  }
  else
  {
    return push(state, **outcome);
  }
}

///
/// read(path): the file's bytes.
/// \param state The calling state.
/// \return How many results there are.
///
auto vfs_read(lua_State* const state) -> int
{
  const auto path = string_argument(*state, 1);
  return run(
    *state,
    path,
    [path](const vfs& files) -> std::expected<std::string, script_error>
    {
      const auto found = files.info(path);
      if(found && found->size > vfs_call_limit)
      {
        return std::unexpected{script_error::too_large};
      }
      return files.read(path);
    },
    [](lua_State& state, const std::string& bytes) -> int
    {
      lua_pushlstring(&state, bytes.data(), bytes.size());
      return 1;
    });
}

///
/// Writes or adds to a file, as write(path, data) or append(path, data).
/// \param state The calling state.
/// \param mode Which.
/// \return How many results there are.
///
auto vfs_put(lua_State& state, const write_mode mode) -> int
{
  const auto path = string_argument(state, 1);
  const auto data = string_argument(state, 2);
  return run(
    state,
    path,
    [path, data, mode](const vfs& files) -> std::expected<void, script_error>
    {
      if(data.size() > vfs_call_limit)
      {
        return std::unexpected{script_error::too_large};
      }
      return files.write(path, data, mode);
    },
    &push_true);
}

///
/// write(path, data): replaces a file.
/// \param state The calling state.
/// \return How many results there are.
///
auto vfs_write(lua_State* const state) -> int
{
  return vfs_put(*state, write_mode::replace);
}

///
/// append(path, data): adds to a file.
/// \param state The calling state.
/// \return How many results there are.
///
auto vfs_append(lua_State* const state) -> int
{
  return vfs_put(*state, write_mode::append);
}

///
/// list(path): the folder's entries, each a table of name and directory.
/// \param state The calling state.
/// \return How many results there are.
///
auto vfs_list(lua_State* const state) -> int
{
  const auto path = string_argument(*state, 1);
  return run(
    *state,
    path,
    [path](const vfs& files) -> std::expected<std::vector<vfs_entry>, script_error> { return files.list(path); },
    [](lua_State& state, const std::vector<vfs_entry>& entries) -> int
    {
      lua_createtable(&state, static_cast<int>(std::min<std::size_t>(entries.size(), 0x7fff'ffffU)), 0);
      auto key = lua_Integer{0};
      for(const auto& entry : entries)
      {
        lua_createtable(&state, 0, 2);
        lua_pushlstring(&state, entry.name.data(), entry.name.size());
        lua_setfield(&state, -2, "name");
        lua_pushboolean(&state, entry.directory ? 1 : 0);
        lua_setfield(&state, -2, "directory");
        lua_rawseti(&state, -2, ++key);
      }
      return 1;
    });
}

///
/// info(path): a table of size, directory and modified.
/// \param state The calling state.
/// \return How many results there are.
///
auto vfs_info_of(lua_State* const state) -> int
{
  const auto path = string_argument(*state, 1);
  return run(
    *state,
    path,
    [path](const vfs& files) -> std::expected<vfs_info, script_error> { return files.info(path); },
    [](lua_State& state, const vfs_info& found) -> int
    {
      lua_createtable(&state, 0, 3);
      lua_pushinteger(&state, static_cast<lua_Integer>(found.size));
      lua_setfield(&state, -2, "size");
      lua_pushboolean(&state, found.directory ? 1 : 0);
      lua_setfield(&state, -2, "directory");
      lua_pushnumber(&state, std::chrono::duration<lua_Number>{found.modified.time_since_epoch()}.count());
      lua_setfield(&state, -2, "modified");
      return 1;
    });
}

///
/// remove(path): removes a file or an empty folder.
/// \param state The calling state.
/// \return How many results there are.
///
auto vfs_remove(lua_State* const state) -> int
{
  const auto path = string_argument(*state, 1);
  return run(
    *state,
    path,
    [path](const vfs& files) -> std::expected<void, script_error> { return files.remove(path); },
    &push_true);
}

} // namespace

///
///
auto push_vfs_functions(lua_State& state, std::shared_ptr<vfs> files) -> void
{
  static constexpr auto functions = std::to_array<std::pair<const char*, lua_CFunction>>({
    {  "read",    &vfs_read},
    { "write",   &vfs_write},
    {"append",  &vfs_append},
    {  "list",    &vfs_list},
    {  "info", &vfs_info_of},
    {"remove",  &vfs_remove},
  });
  lua_createtable(&state, 0, static_cast<int>(functions.size()));
  push_files_box(state, std::move(files));
  for(const auto& [name, function] : functions)
  {
    lua_pushvalue(&state, -1);
    lua_pushcclosure(&state, function, 1);
    lua_setfield(&state, -3, name);
  }
  lua_pop(&state, 1);
}

} // namespace arude::script::detail
