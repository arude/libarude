///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/exception_report.hpp"

#include <lua.h>

#include <string>

namespace arude::script::detail
{

///
/// Wraps a C++ function as a lua_CFunction that turns the C++ exceptions it
/// throws into Lua errors carrying their report.
///
/// Lua is compiled as C++, so its own errors are C++ exceptions too: a
/// pointer to a struct internal to Lua. A handler for void* catches that
/// pointer, so they are passed on untouched. Anything else would reach Lua's
/// own catch-all, which raises an error without a message, so everything
/// else is caught and reported through arude::exception_report(). The Lua
/// error is raised after the handler has finished, never from inside it.
///
/// \tparam Function The function, taking the state by reference.
/// \param state The calling state.
/// \return What Function returns: the number of results it pushed.
///
template<int (*Function)(lua_State&)>
auto guarded(lua_State* const state) -> int
{
  auto report = std::string{};
  try
  {
    return Function(*state);
  }
  catch(void*) // NOLINT(misc-throw-by-value-catch-by-reference): Lua's own errors are pointers; passed on.
  {
    throw;
  }
  catch(...)
  {
    report = exception_report();
  }
  lua_pushlstring(state, report.data(), report.size());
  return lua_error(state);
}

} // namespace arude::script::detail
