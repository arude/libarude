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
#include "arude/script/bind.hpp"
#include "script/lib/base_library.hpp"

#include <lauxlib.h>
#include <lua.h>

#include <source_location>

namespace arude::script::detail
{
namespace
{

///
/// arude.enum.name(enum_table, value): the name a value has in an enum table.
/// A bound enum is a read-only table whose entries only pairs() sees, so the
/// table is walked through its __pairs if it has one.
/// \param state The calling state.
/// \return 1: the name, or nil if no entry has that value.
///
auto name(lua_State* const state) -> int
{
  luaL_checktype(state, 1, LUA_TTABLE);
  luaL_checkany(state, 2);
  lua_settop(state, 2);
  if(luaL_getmetafield(state, 1, "__pairs") == LUA_TNIL)
  {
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

  // Stack: table, value, iterator, state, control.
  lua_pushvalue(state, 1);
  lua_call(state, 1, 3);
  while(true)
  {
    lua_pushvalue(state, 3);
    lua_pushvalue(state, 4);
    lua_pushvalue(state, 5);
    lua_call(state, 2, 2);
    if(lua_isnil(state, -2) || lua_rawequal(state, -1, 2) != 0)
    {
      lua_pop(state, 1);
      return 1;
    }
    lua_pop(state, 1);
    lua_replace(state, 5);
  }
}

} // namespace

///
///
auto register_enum(lua_State& state) -> void
{
  open_module<void>(state, "arude.enum", nullptr, std::source_location::current())
    .doc("Helpers for bound enums, which are read-only tables of names to values.")
    .function("name", &name)
    .doc("The name a value has in an enum table, or nil if no entry has it.")
    .params("enum_table: table", "value: any")
    .returns("string?");
}

} // namespace arude::script::detail
