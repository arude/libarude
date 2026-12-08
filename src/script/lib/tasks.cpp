///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude.tasks and arude.timer, the C++ half: the context's clock, and
/// running what is due. The tasks, the timers and their scheduler are written
/// in Lua, in src/script/lua/tasks.lua and timer.lua.
///
#include "arude/script/context.hpp"
#include "arude/script/detail/binding.hpp"
#include "script/detail/context_impl.hpp"
#include "script/detail/guarded.hpp"
#include "script/lib/base_library.hpp"

#include <lua.h>

#include <chrono>
#include <cstddef>
#include <optional>
#include <source_location>

namespace arude::script::detail
{
namespace
{

///
/// now(): the context's clock, in seconds.
/// \param state The calling state.
/// \return 1: the time.
///
auto push_now(lua_State& state) -> int
{
  lua_pushnumber(&state, to_seconds(clock_now(state)));
  return 1;
}

///
/// Pushes one of the functions of the scheduler tasks.lua hands C++.
/// \param state The state.
/// \param name The function's name.
///
auto push_scheduler_function(lua_State& state, const char* const name) -> void
{
  push_internal_table(state);
  lua_getfield(&state, -1, "scheduler");
  lua_getfield(&state, -1, name);
  lua_replace(&state, -3);
  lua_pop(&state, 1);
}

} // namespace

///
///
auto register_tasks(lua_State& state) -> void
{
  protect(
    state,
    [](lua_State& protected_state) -> void
    {
      push_internal_table(protected_state);
      lua_pushcfunction(&protected_state, &guarded<&push_now>);
      lua_setfield(&protected_state, -2, "now");
    },
    std::source_location::current());
}

///
///
auto clock_now(lua_State& state) -> std::chrono::steady_clock::time_point
{
  const auto& clock = context::impl_t::owner_of(state).options().clock;
  return clock ? clock() : std::chrono::steady_clock::now();
}

///
///
auto to_seconds(const std::chrono::steady_clock::time_point time) -> double
{
  return std::chrono::duration<double>{time.time_since_epoch()}.count();
}

///
///
auto run_due(lua_State& state, const std::chrono::steady_clock::time_point now) -> std::size_t
{
  // What is scheduled from here on waits for the next run, so a timer due
  // again at once cannot keep this one going for ever.
  auto last_sequence = lua_Integer{0};
  protect(
    state,
    [&last_sequence](lua_State& protected_state) -> void
    {
      push_scheduler_function(protected_state, "sequence");
      lua_call(&protected_state, 0, 1);
      last_sequence = lua_tointeger(&protected_state, -1);
    },
    std::source_location::current());

  auto ran = std::size_t{0};
  auto more = true;
  while(more)
  {
    // One call each, so one that runs too long costs the others nothing. One
    // that fails was taken off the schedule before it ran, so the loop goes
    // on to the next.
    more = false;
    const auto finished = call_isolated(
      state,
      "A task or timer",
      [&more, &last_sequence, now](lua_State& protected_state) -> void
      {
        push_scheduler_function(protected_state, "run_next");
        lua_pushnumber(&protected_state, to_seconds(now));
        lua_pushinteger(&protected_state, last_sequence);
        lua_call(&protected_state, 2, 1);
        more = lua_toboolean(&protected_state, -1) != 0;
      });
    if(more || !finished)
    {
      ++ran;
      more = true;
    }
  }
  return ran;
}

///
///
auto next_due(lua_State& state) -> std::optional<std::chrono::steady_clock::time_point>
{
  auto due = std::optional<std::chrono::steady_clock::time_point>{};
  protect(
    state,
    [&due](lua_State& protected_state) -> void
    {
      push_scheduler_function(protected_state, "next_due");
      lua_call(&protected_state, 0, 1);
      if(lua_isnumber(&protected_state, -1) != 0)
      {
        due = std::chrono::steady_clock::time_point{std::chrono::duration_cast<std::chrono::steady_clock::duration>(
          std::chrono::duration<double>{lua_tonumber(&protected_state, -1)})};
      }
    },
    std::source_location::current());
  return due;
}

} // namespace arude::script::detail
