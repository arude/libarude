///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude.traceback, the one function of the debug library scripts keep.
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
/// arude.traceback([message [, level]]): debug.traceback without its thread
/// argument, for xpcall. A message that is neither a string nor nil comes
/// back unchanged, as debug.traceback does it, so an error object survives.
/// \param state The calling state.
/// \return 1: the traceback, or the message.
///
auto traceback(lua_State* const state) -> int
{
  const auto* const message = lua_tostring(state, 1);
  if(message == nullptr && !lua_isnoneornil(state, 1))
  {
    lua_pushvalue(state, 1);
    return 1;
  }
  luaL_traceback(state, state, message, static_cast<int>(luaL_optinteger(state, 2, 1)));
  return 1;
}

} // namespace

///
///
auto register_traceback(lua_State& state) -> void
{
  open_module<void>(state, "arude", nullptr, std::source_location::current())
    .function("traceback", &traceback)
    .doc(
      "debug.traceback for xpcall: the message with a stack traceback after it. A message that is neither a "
      "string nor nil comes back unchanged.")
    .params("message: any", "level: integer?")
    .returns("any");
}

} // namespace arude::script::detail
