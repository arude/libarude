///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The compiled half of arude/script/bind.hpp: what its templates call that
/// needs no template, and so lives in src/script/detail/binding.cpp. Not for
/// use outside bind.hpp.
///
#pragma once

#include "arude/script/registry.hpp"
#include "arude/script/vfs.hpp"

#include <lua.h>

#include <source_location>
#include <string_view>
#include <type_traits>
#include <vector>

namespace arude::script::detail
{

///
/// Work to run in protected mode, given the state and its data.
///
using protected_body_t = void (*)(lua_State& state, void* data);

///
/// Returns the registry of the context that owns a state.
/// \param state A state a context opened.
/// \return The context's registry.
///
[[nodiscard]] auto registry_of(lua_State& state) -> registry&;

///
/// Runs work in protected mode, so that a Lua error inside it, running out of
/// memory included, becomes an exception rather than ending the process.
/// What the work leaves on the stack is dropped.
/// \param state The state.
/// \param body The work.
/// \param data What the work is given.
/// \param loc The caller, reported by an exception.
/// \throws exception_t script_error::memory or script_error::runtime for a
///         Lua error. A C++ exception the work throws is thrown again here,
///         after the protected call has ended.
///
auto run_protected(lua_State& state, protected_body_t body, void* data, std::source_location loc) -> void;

///
/// Runs a callable in protected mode; see run_protected().
/// \param state The state.
/// \param body The callable, given the state.
/// \param loc The caller, reported by an exception.
///
auto protect(lua_State& state, auto&& body, std::source_location loc) -> void;

///
/// Turns the exception being handled into one LuaBridge3 raises as a Lua
/// error: Lua's own errors pass unchanged, and anything else becomes a
/// std::runtime_error holding its arude::exception_report(). Call it only
/// from inside a catch block.
///
[[noreturn]] auto rethrow_for_lua() -> void;

///
/// Says whether a name can be a member of a module: a Lua name, which is
/// letters, digits and "_", not starting with a digit, and not a reserved
/// word.
/// \param name The name.
/// \return Whether it can.
///
[[nodiscard]] auto is_valid_name(std::string_view name) -> bool;

///
/// Pushes the set of read-only tables: a table whose keys are every table
/// rawset() must refuse, created the first time. The context hands it to the
/// prelude, which adds what it freezes; every module is in it from its start.
/// \param state The state.
///
auto push_frozen_set(lua_State& state) -> void;

///
/// Pushes the internal table, created the first time: where C++ and the
/// embedded Lua hand each other what scripts must not reach, such as the
/// function that creates a bound signal. Scripts never see it.
/// \param state The state.
///
auto push_internal_table(lua_State& state) -> void;

///
/// Pushes a module, creating it and every module above it that does not exist
/// yet. A module is an empty, read-only table: reading a member finds it, or
/// calls its getter if it is a property; writing calls a property's setter
/// and is refused otherwise; pairs() lists the members with their values.
/// \param state The state.
/// \param path The module's path, with "." between the parts.
/// \throws exception_t script_error::invalid_path if a part is not a valid
///         name, or names something that is not a module.
///
auto push_module(lua_State& state, std::string_view path) -> void;

///
/// Pushes a new read-only table, which is a module that nothing holds yet.
/// \param state The state.
/// \param path What the table is called in messages.
///
auto push_sealed_table(lua_State& state, std::string_view path) -> void;

///
/// Pushes the table holding a module's plain members. Writing to it adds a
/// member without the checks add_member() makes; for the prelude, which adds
/// the parts of arude written in Lua.
/// \param state The state.
/// \param module Where the module is on the stack.
///
auto push_module_values(lua_State& state, int module) -> void;

///
/// Adds a member to a module, popping its value.
/// \param state The state, with the value on top.
/// \param module Where the module is on the stack.
/// \param name The member's name.
/// \param check_name Whether the name must be a Lua name; an enumerator, which
///        scripts may index with a string, need not be.
/// \throws exception_t script_error::invalid_path if the name is not valid,
///         or taken.
///
auto add_member(lua_State& state, int module, std::string_view name, bool check_name = true) -> void;

///
/// Adds a property to a module, popping its getter and, if it is writable,
/// its setter above it.
/// \param state The state, with the getter, and the setter if any, on top.
/// \param module Where the module is on the stack.
/// \param name The property's name.
/// \param writable Whether a setter is there.
/// \throws exception_t As add_member() does.
///
auto add_property(lua_State& state, int module, std::string_view name, bool writable) -> void;

///
/// Pushes a lua_CFunction wrapped so that what it throws becomes a Lua error,
/// as rethrow_for_lua() describes.
/// \param state The state.
/// \param function The function.
///
auto push_guarded(lua_State& state, lua_CFunction function) -> void;

///
/// Makes a member of a module warn on its first use that it is deprecated,
/// and note the use in the registry. The member's descriptor must carry the
/// deprecation already.
/// \param state The state.
/// \param module Where the module is on the stack.
/// \param name The member's name: a function or a property.
/// \param path The member's path.
///
auto deprecate_member(lua_State& state, int module, std::string_view name, std::string_view path) -> void;

///
/// Notes the use of a deprecated element and, on its first use, warns about
/// it. For the members of a type, whose functions cannot be wrapped later.
/// \param state The calling state.
/// \param path The element's path; its descriptor carries the deprecation.
///
auto note_deprecated_use(lua_State& state, std::string_view path) -> void;

///
/// Makes a function of a module check one of its arguments before the call:
/// that it is a virtual path the function may use as asked.
/// \param state The state.
/// \param module Where the module is on the stack.
/// \param name The function's name.
/// \param index The argument's position, from 1.
/// \param mode What the function uses the path for.
/// \throws exception_t script_error::invalid_path if the member is not a
///         function.
///
auto check_path_argument(lua_State& state, int module, std::string_view name, int index, access mode) -> void;

///
/// Pushes the hidden table bound types are registered in. Scripts never see
/// it; they meet bound types only as the objects functions return.
/// \param state The state.
///
auto push_type_table(lua_State& state) -> void;

///
/// Applies .params() to a descriptor: each name may carry a type after ": ",
/// which replaces the one read from the signature, and "..." marks a function
/// that takes any number of further arguments.
/// \param element The descriptor.
/// \param names The names.
/// \throws exception_t script_error::invalid_path if there are more names
///         than parameters, other than "...", or a name is not valid.
///
auto apply_params(descriptor& element, const std::vector<std::string_view>& names) -> void;

///
/// Pushes the error object a function returning a std::expected returns as
/// its second result: a table with code and message, which tostring() turns
/// into the message.
/// \param state The state.
/// \param code The error's name, such as "not_found".
/// \param message Readable text.
///
auto push_error(lua_State& state, std::string_view code, std::string_view message) -> void;

///
///
auto protect(lua_State& state, auto&& body, const std::source_location loc) -> void
{
  using body_t = std::remove_reference_t<decltype(body)>;
  run_protected(
    state,
    [](lua_State& protected_state, void* const data) -> void { (*static_cast<body_t*>(data))(protected_state); },
    static_cast<void*>(&body),
    loc);
}

} // namespace arude::script::detail
