///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude.signals, the C++ half: reporting a callback that failed, and the use
/// of a deprecated signal. The signals
/// themselves are written in Lua, in src/script/lua/signals.lua.
///
#include "arude/script/context.hpp"
#include "arude/script/detail/binding.hpp"
#include "script/detail/context_impl.hpp"
#include "script/detail/guarded.hpp"
#include "script/lib/base_library.hpp"

#include <lauxlib.h>
#include <lua.h>

#include <cstddef>
#include <format>
#include <source_location>
#include <string_view>

namespace arude::script::detail
{
namespace
{

///
/// report(signal_name, message): reports a callback that raised an error,
/// through the context, which logs it.
/// \param state The calling state.
/// \return 0.
///
auto report_failure(lua_State& state) -> int
{
  auto name_size = std::size_t{0};
  const auto* const name = luaL_checklstring(&state, 1, &name_size);
  auto message_size = std::size_t{0};
  const auto* const message = luaL_tolstring(&state, 2, &message_size);
  context::impl_t::owner_of(state).report_failure(
    std::format("A callback of {}", std::string_view{name, name_size}), std::string_view{message, message_size});
  return 0;
}

///
/// note_deprecated(path): notes the use of a deprecated signal, which warns
/// the first time.
/// \param state The calling state.
/// \return 0.
///
auto note_deprecated(lua_State& state) -> int
{
  auto size = std::size_t{0};
  const auto* const path = luaL_checklstring(&state, 1, &size);
  note_deprecated_use(state, std::string_view{path, size});
  return 0;
}

} // namespace

///
///
auto register_signals(lua_State& state) -> void
{
  protect(
    state,
    [](lua_State& protected_state) -> void
    {
      push_internal_table(protected_state);
      lua_pushcfunction(&protected_state, &guarded<&report_failure>);
      lua_setfield(&protected_state, -2, "report");
      lua_pushcfunction(&protected_state, &guarded<&note_deprecated>);
      lua_setfield(&protected_state, -2, "note_deprecated");
    },
    std::source_location::current());
}

} // namespace arude::script::detail
