///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude.log, and the print() that writes through it.
///
#include "arude/log.hpp"
#include "arude/enum.hpp"
#include "arude/script/bind.hpp"
#include "arude/script/context.hpp"
#include "arude/script/detail/binding.hpp"
#include "script/detail/context_impl.hpp"
#include "script/detail/debug_hook.hpp"
#include "script/detail/guarded.hpp"
#include "script/lib/base_library.hpp"

#include <lauxlib.h>
#include <lua.h>

#include <cstddef>
#include <format>
#include <iterator>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>

namespace arude::script::detail
{
namespace
{

// The longest message a script may log; anything beyond is cut off, so a
// script cannot fill the log with one call.
inline constexpr auto max_message_size = std::size_t{16} * 1024;

// The channel print() writes to.
inline constexpr auto print_channel = std::string_view{"lua"};

// Where string.format is kept, as it was when the library was registered, so
// a script replacing string.format changes nothing here.
inline constexpr auto format_key = "arude.script.format";

///
/// \param state The state, inside a function called from Lua.
/// \return " (file:line)" for the Lua code that called that function, or
///         nothing if it was not called from Lua.
///
auto source_of(lua_State& state) -> std::string
{
  const auto where = caller_location(state);
  return where.empty() ? where : std::format(" ({})", where);
}

///
/// Cuts a message down to the size allowed, and adds where it came from.
/// \param message The message.
/// \param state The state, inside a function called from Lua.
/// \return The message as it is logged.
///
auto finished(std::string message, lua_State& state) -> std::string
{
  if(message.size() > max_message_size)
  {
    message.resize(max_message_size);
    message.append(" [truncated]");
  }
  return message.append(source_of(state));
}

///
/// Says whether a record at a level goes anywhere: to the log, or to a
/// debugger, which shows everything scripts write whatever the log keeps.
/// \param state The calling state.
/// \param level The record's level.
/// \return Whether it does.
///
auto is_heard(lua_State& state, const log_level level) -> bool
{
  return level >= log_global_log_level() || context::impl_t::owner_of(state).debugger() != nullptr;
}

///
/// Logs a record, and tells a debugger attached of it.
/// \param state The calling state.
/// \param level The record's level.
/// \param channel Its channel.
/// \param message Its message, finished.
///
auto emit(lua_State& state, const log_level level, const std::string_view channel, std::string message) -> void
{
  if(auto* const debugger = context::impl_t::owner_of(state).debugger(); debugger != nullptr)
  {
    debugger->output(channel, message);
  }
  if(level >= log_global_log_level())
  {
    log(level, channel, std::move(message));
  }
}

///
/// arude.log.<level>(channel, message, ...): extra arguments mean
/// string.format(message, ...), applied only if the level is logged at all.
/// \param state The calling state.
/// \param level The level to log at.
/// \return 0; nothing is returned to Lua.
///
auto write(lua_State& state, const log_level level) -> int
{
  auto channel_size = std::size_t{0};
  const auto* const channel = luaL_checklstring(&state, 1, &channel_size);
  luaL_checkany(&state, 2);
  if(!is_heard(state, level))
  {
    return 0;
  }
  if(lua_gettop(&state) > 2)
  {
    lua_getfield(&state, LUA_REGISTRYINDEX, format_key);
    lua_insert(&state, 2);
    lua_call(&state, lua_gettop(&state) - 2, 1);
  }
  auto message_size = std::size_t{0};
  const auto* const message = luaL_tolstring(&state, 2, &message_size);
  emit(state, level, std::string_view{channel, channel_size}, finished(std::string{message, message_size}, state));
  return 0;
}

///
/// \tparam Level The level the function logs at.
/// \param state The calling state.
/// \return 0.
///
template<log_level Level>
auto write_at(lua_State& state) -> int
{
  return write(state, Level);
}

///
/// arude.log.enabled(level): whether a record at that level would be logged.
/// \param state The calling state.
/// \return 1: the answer.
///
auto enabled(lua_State& state) -> int
{
  const auto* const name = luaL_checkstring(&state, 1);
  const auto level = enum_cast<log_level>(std::string_view{name});
  if(!level || *level == log_level::off)
  {
    return luaL_argerror(&state, 1, "not a log level: debug, info, warn, error or critical");
  }
  lua_pushboolean(&state, *level >= log_global_log_level() ? 1 : 0);
  return 1;
}

///
/// print(...): its arguments as tostring() writes them, separated by tabs,
/// logged at info.
/// \param state The calling state.
/// \return 0.
///
auto print(lua_State& state) -> int
{
  if(!is_heard(state, log_level::info))
  {
    return 0;
  }
  auto message = std::string{};
  const auto count = lua_gettop(&state);
  for(auto index = 1; index <= count; ++index)
  {
    if(index > 1)
    {
      message.push_back('\t');
    }
    auto size = std::size_t{0};
    const auto* const text = luaL_tolstring(&state, index, &size);
    message.append(text, size);
    lua_pop(&state, 1);
  }
  emit(state, log_level::info, print_channel, finished(std::move(message), state));
  return 0;
}

} // namespace

///
///
auto caller_location(lua_State& state) -> std::string
{
  // The first frame up that is Lua code: a C function in between, such as
  // pcall() or a module's __index, has no line.
  auto debug = lua_Debug{};
  for(auto level = 1; lua_getstack(&state, level, &debug) != 0; ++level)
  {
    if(lua_getinfo(&state, "Sl", &debug) != 0 && debug.currentline > 0)
    {
      return std::format("{}:{}", std::data(debug.short_src), debug.currentline);
    }
  }
  return {};
}

///
///
auto register_log(lua_State& state) -> void
{
  protect(
    state,
    [](lua_State& protected_state) -> void
    {
      lua_getglobal(&protected_state, "string");
      lua_getfield(&protected_state, -1, "format");
      lua_setfield(&protected_state, LUA_REGISTRYINDEX, format_key);
      lua_pushcfunction(&protected_state, &guarded<&print>);
      lua_setglobal(&protected_state, "print");
    },
    std::source_location::current());

  auto log_module = open_module<void>(state, "arude.log", nullptr, std::source_location::current());
  log_module.doc(
    "Writes to the host's log. A message with arguments after it is string.format(message, ...), "
    "formatted only if the level is logged, and is cut off at 16 KiB. Each record says which file "
    "and line it came from.");
  const auto add_level = [&log_module](const std::string_view name, const lua_CFunction function) -> void
  {
    log_module.function(name, function)
      .doc(std::format("Logs at {}.", name))
      .params("channel: string", "message: any", "...");
  };
  add_level("debug", &guarded<&write_at<log_level::debug>>);
  add_level("info", &guarded<&write_at<log_level::info>>);
  add_level("warn", &guarded<&write_at<log_level::warn>>);
  add_level("error", &guarded<&write_at<log_level::error>>);
  add_level("critical", &guarded<&write_at<log_level::critical>>);
  log_module.function("enabled", &guarded<&enabled>)
    .doc("Whether a record at a level would be logged, to skip work for one that would not.")
    .params(R"(level: "debug"|"info"|"warn"|"error"|"critical")")
    .returns("boolean");
}

} // namespace arude::script::detail
