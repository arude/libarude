///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The base library every state gets as the global arude: the registration
/// of each part, and arude::script::detail::inspect(), which the context uses
/// as well.
///
#pragma once

#include "arude/script/context_options.hpp"

#include <lua.h>

#include <string>

namespace arude::script::detail
{

///
/// How inspect() writes a value.
///
struct inspect_options final
{
  ///
  /// How deep inspect() goes into nested tables by default.
  ///
  static constexpr auto default_depth = 16;

  ///
  /// The deepest a caller may ask for. Each level takes C stack, so the depth
  /// is bounded like any other recursion.
  ///
  static constexpr auto max_depth = 100;

  ///
  /// One entry per line, indented, rather than all on one line.
  ///
  bool block = false;

  ///
  /// How many levels of nested tables are written out; deeper ones are written
  /// as {...}.
  ///
  int depth = default_depth;
};

///
/// Registers the whole base library, as the global arude, and print(). Run in
/// protected mode, on a state whose sandbox is ready.
/// \param state The state.
/// \param options The context's options, which arude.info reports from.
///
auto register_base_library(lua_State& state, const context_options& options) -> void;

///
/// Adds arude.log, and replaces print() with one that logs.
/// \param state The state, with the arude table on top.
///
auto register_log(lua_State& state) -> void;

///
/// Adds arude.inspect.
/// \param state The state, with the arude table on top.
///
auto register_inspect(lua_State& state) -> void;

///
/// Adds arude.info.
/// \param state The state, with the arude table on top.
/// \param application What the host says about itself.
///
auto register_info(lua_State& state, const application_info& application) -> void;

///
/// Adds arude.time.
/// \param state The state, with the arude table on top.
///
auto register_time(lua_State& state) -> void;

///
/// Adds arude.traceback.
/// \param state The state, with the arude table on top.
///
auto register_traceback(lua_State& state) -> void;

///
/// Adds arude.enum.
/// \param state The state, with the arude table on top.
///
auto register_enum(lua_State& state) -> void;

///
/// Says where the Lua code is that called the running C function, directly
/// or through other C functions.
/// \param state The state, inside a C function.
/// \return "file:line", or nothing if no Lua code is on the stack.
auto caller_location(lua_State& state) -> std::string;

///
/// Writes a value as readable text, as arude.inspect() does. Tables are
/// written with their array part first and their other keys sorted, a table
/// already being written further up as <cycle>, and anything that is neither
/// a table nor a plain value through its __tostring or __name. Must be called
/// in protected mode: it can raise Lua errors.
/// \param state The state.
/// \param index Where the value is.
/// \param options How to write it.
/// \return The text.
///
auto inspect(lua_State& state, int index, const inspect_options& options) -> std::string;

} // namespace arude::script::detail
