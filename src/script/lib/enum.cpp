///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude.enum: reverse lookup for enums, which reach Lua as tables of names
/// to values.
///
#include "script/lib/base_library.hpp"

#include <lauxlib.h>
#include <lua.h>

namespace arude::script::detail
{
namespace
{

///
/// arude.enum.name(enum_table, value): the name a value has in an enum table.
/// \param state The calling state.
/// \return 1: the name, or nil if no entry has that value.
///
auto name(lua_State* const state) -> int
{
  luaL_checktype(state, 1, LUA_TTABLE);
  luaL_checkany(state, 2);
  lua_pushnil(state);
  while(lua_next(state, 1) != 0)
  {
    if(lua_rawequal(state, -1, 2) != 0)
    {
      lua_pop(state, 1);
      return 1;
    }
    lua_pop(state, 1);
  }
  lua_pushnil(state);
  return 1;
}

} // namespace

///
///
auto register_enum(lua_State& state) -> void
{
  lua_createtable(&state, 0, 1);
  lua_pushcfunction(&state, &name);
  lua_setfield(&state, -2, "name");
  lua_setfield(&state, -2, "enum");
}

} // namespace arude::script::detail
