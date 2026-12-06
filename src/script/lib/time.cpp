///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude.time: a monotonic clock for measuring, and the wall clock.
///
#include "script/lib/base_library.hpp"

#include <lua.h>

#include <chrono>

namespace arude::script::detail
{
namespace
{

///
/// arude.time.now(): seconds on a clock that never goes back, from an
/// arbitrary start. Only differences between two readings mean anything.
/// \param state The calling state.
/// \return 1: the seconds, with fractions.
///
auto now(lua_State* const state) -> int
{
  const auto since = std::chrono::steady_clock::now().time_since_epoch();
  lua_pushnumber(state, std::chrono::duration<lua_Number>{since}.count());
  return 1;
}

///
/// arude.time.wall(): seconds since 1970-01-01 UTC on the wall clock, which
/// can jump when the system clock is set.
/// \param state The calling state.
/// \return 1: the seconds, with fractions.
///
auto wall(lua_State* const state) -> int
{
  const auto since = std::chrono::system_clock::now().time_since_epoch();
  lua_pushnumber(state, std::chrono::duration<lua_Number>{since}.count());
  return 1;
}

} // namespace

///
///
auto register_time(lua_State& state) -> void
{
  lua_createtable(&state, 0, 2);
  lua_pushcfunction(&state, &now);
  lua_setfield(&state, -2, "now");
  lua_pushcfunction(&state, &wall);
  lua_setfield(&state, -2, "wall");
  lua_setfield(&state, -2, "time");
}

} // namespace arude::script::detail
