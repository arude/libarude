///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Addons' saved variables, the globals their manifests name, kept between
/// runs as data: saved_values, what is read out of an environment, and the
/// functions moving them between Lua, memory and files.
///
#pragma once

#include <lua.h>
#include <rfl/Generic.hpp>

#include <cstddef>
#include <filesystem>
#include <source_location>
#include <span>
#include <string>
#include <vector>

namespace arude::script::detail
{

///
/// How deep the tables of a saved variable may nest; deeper ones are not
/// saved. Well inside what every arude::config format reads back.
///
inline constexpr auto saved_depth_limit = std::size_t{16};

///
/// Saved variables read out of an environment.
///
struct saved_values final
{
  rfl::Generic::Object values;       ///< By name; a variable that is nil is not there.
  std::vector<std::string> problems; ///< What was left out, and why, as "db.list[3]: a function cannot be saved".
};

///
/// Reads saved variables out of an environment, as data: booleans, numbers,
/// UTF-8 strings, and tables of them, with either string keys or the keys of
/// a sequence. What else they hold is left out and named in the problems.
/// Only the environment's own fields are read, never the globals behind it,
/// and metatables are passed over. Call it in protected mode.
/// \param state The state.
/// \param environment The environment's index on the stack.
/// \param names The names of the variables.
/// \return The values, and the problems.
///
[[nodiscard]] auto read_saved_variables(lua_State& state, int environment, std::span<const std::string> names)
  -> saved_values;

///
/// Sets saved variables in an environment. Call it in protected mode.
/// \param state The state.
/// \param environment The environment's index on the stack.
/// \param values The values, by name.
/// \param names The names to set; values by other names are passed over.
///
auto write_saved_variables(
  lua_State& state, int environment, const rfl::Generic::Object& values, std::span<const std::string> names) -> void;

///
/// Reads saved variables from a file.
/// \param file The file.
/// \param loc The caller, reported by an exception.
/// \return The values; empty if there is no file.
/// \throws arude::config::exception_t If it cannot be read or does not parse.
///
[[nodiscard]] auto
load_saved_variables(const std::filesystem::path& file, std::source_location loc = std::source_location::current())
  -> rfl::Generic::Object;

///
/// Writes saved variables to a file, through a temporary file renamed over
/// it, making its folder if need be.
/// \param file The file.
/// \param values The values.
/// \param loc The caller, reported by an exception.
/// \throws arude::config::exception_t If it cannot be written.
///
auto store_saved_variables(
  const std::filesystem::path& file,
  const rfl::Generic::Object& values,
  std::source_location loc = std::source_location::current()) -> void;

} // namespace arude::script::detail
