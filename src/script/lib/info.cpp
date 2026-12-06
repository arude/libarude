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
#include "arude/script/bind.hpp"
#include "arude/script/context_options.hpp"
#include "script/lib/base_library.hpp"

#include <lua.h>

#include <source_location>
#include <string>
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

} // namespace

///
///
auto register_info(lua_State& state, const application_info& application) -> void
{
  open_module<void>(state, "arude.info", nullptr, std::source_location::current())
    .doc("What scripts are told about the application and the platform.")
    .value("name", application.name)
    .doc("The application's name.")
    .value("version", application.version)
    .doc("The application's version, written however the application writes it.")
    .value("api_level", application.api_level)
    .doc("The level of the application's scripting API, which addons say they were written for.")
    .value("lua_version", std::string{LUA_RELEASE})
    .doc("The Lua release, such as \"Lua 5.5.1\".")
    .value("platform", std::string{platform()})
    .doc("linux, windows, macos, android, or unknown on any other platform.");
}

} // namespace arude::script::detail
