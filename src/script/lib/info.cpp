///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude.info, what scripts are told about the application and the platform.
///
#include "arude/script/context_options.hpp"
#include "script/lib/base_library.hpp"

#include <lua.h>

#include <string_view>

namespace arude::script::detail
{
namespace
{

///
/// \return The platform the library was built for, as scripts see it.
///
consteval auto platform() -> std::string_view
{
#if (defined __ANDROID__)
  return "android";
#elif (defined _WIN32)
  return "windows";
#elif (defined __APPLE__)
  return "macos";
#elif (defined __linux__)
  return "linux";
#else
  return "unknown";
#endif // #if (defined __ANDROID__)
}

///
/// Sets a string field of the table on top.
/// \param state The state.
/// \param name The field.
/// \param value The string.
///
auto set_string(lua_State& state, const char* const name, const std::string_view value) -> void
{
  lua_pushlstring(&state, value.data(), value.size());
  lua_setfield(&state, -2, name);
}

} // namespace

///
///
auto register_info(lua_State& state, const application_info& application) -> void
{
  lua_createtable(&state, 0, 5);
  set_string(state, "name", application.name);
  set_string(state, "version", application.version);
  lua_pushinteger(&state, static_cast<lua_Integer>(application.api_level));
  lua_setfield(&state, -2, "api_level");
  set_string(state, "lua_version", LUA_RELEASE);
  set_string(state, "platform", platform());
  lua_setfield(&state, -2, "info");
}

} // namespace arude::script::detail
