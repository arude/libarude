///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "script/detail/files_box.hpp"

#include "arude/script/vfs.hpp"

#include <lauxlib.h>
#include <lua.h>

#include <memory>
#include <utility>

namespace arude::script::detail
{

namespace
{

// The name of the metatable of a files box.
inline constexpr auto files_box_name = "arude.files";

///
/// The __gc of a box: releases the files.
/// \param state The state, with the box as the one argument.
/// \return 0: no results.
///
auto destroy_files_box(lua_State* const state) -> int
{
  std::destroy_at(static_cast<std::shared_ptr<vfs>*>(lua_touserdata(state, 1)));
  return 0;
}

} // namespace

///
///
auto register_files_box(lua_State& state) -> void
{
  luaL_newmetatable(&state, files_box_name);
  lua_pushcfunction(&state, &destroy_files_box);
  lua_setfield(&state, -2, "__gc");
  lua_pop(&state, 1);
}

///
///
auto push_files_box(lua_State& state, std::shared_ptr<vfs> files) -> void
{
  // Lua aligns a userdata block for any type, and raises an error before the
  // construction if it cannot allocate one.
  auto* const block = lua_newuserdatauv(&state, sizeof(files), 0);
  std::construct_at(static_cast<std::shared_ptr<vfs>*>(block), std::move(files));
  luaL_setmetatable(&state, files_box_name);
}

///
///
auto files_in_box(lua_State& state, const int index) -> const vfs&
{
  return **static_cast<const std::shared_ptr<vfs>*>(lua_touserdata(&state, index));
}

} // namespace arude::script::detail
