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
#include "arude/script/registry.hpp"

#include <lua.h>

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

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
/// Registers the whole base library, as the module arude, and print(). Run
/// outside protected mode, on a state whose sandbox is ready: each step
/// protects itself, so what fails is reported as the exception it is.
/// \param state The state.
/// \param options The context's options, which arude.info reports from.
/// \throws exception_t If a step fails.
///
auto register_base_library(lua_State& state, const context_options& options) -> void;

///
/// Adds arude.log, and replaces print() with one that logs.
/// \param state The state.
///
auto register_log(lua_State& state) -> void;

///
/// Adds arude.inspect.
/// \param state The state.
///
auto register_inspect(lua_State& state) -> void;

///
/// Adds arude.info.
/// \param state The state.
/// \param application What the host says about itself.
///
auto register_info(lua_State& state, const application_info& application) -> void;

///
/// Adds arude.time.
/// \param state The state.
///
auto register_time(lua_State& state) -> void;

///
/// Adds arude.traceback.
/// \param state The state.
///
auto register_traceback(lua_State& state) -> void;

///
/// Adds arude.enum.
/// \param state The state.
///
auto register_enum(lua_State& state) -> void;

///
/// Hands the embedded signals what they report a failed callback through.
/// \param state The state.
///
auto register_signals(lua_State& state) -> void;

///
/// Hands the embedded tasks and timers the context's clock.
/// \param state The state.
///
auto register_tasks(lua_State& state) -> void;

///
/// Reads the clock context_options::clock gives.
/// \param state The state of a context.
/// \return The time.
///
[[nodiscard]] auto clock_now(lua_State& state) -> std::chrono::steady_clock::time_point;

///
/// \param time A time on the context's clock.
/// \return It in seconds, as scripts see times.
///
[[nodiscard]] auto to_seconds(std::chrono::steady_clock::time_point time) -> double;

///
/// Runs the tasks and timers due; see context::run_due().
/// \param state The state of a context.
/// \param now The time.
/// \return How many ran.
///
auto run_due(lua_State& state, std::chrono::steady_clock::time_point now) -> std::size_t;

///
/// Says when the next task or timer is due; see context::next_due().
/// \param state The state of a context.
/// \return The time, or nothing.
///
[[nodiscard]] auto next_due(lua_State& state) -> std::optional<std::chrono::steady_clock::time_point>;

///
/// Records the descriptors of a part of arude written in Lua, read from the
/// Lua Language Server annotations in its source: the module, described by
/// the file's comment "--- <path>: ...", and each "function M.name(" with
/// the description, ---@param and ---@return lines above it. A ---@generic
/// type becomes any.
/// \param bindings Where to record them.
/// \param path The module's path, such as "arude.table".
/// \param source The file's text.
/// \throws exception_t script_error::invalid_path if a path is taken.
///
auto describe_lua_module(registry& bindings, std::string_view path, std::string_view source) -> void;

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
