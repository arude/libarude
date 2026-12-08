///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "arude/script/detail/binding.hpp"

#include "arude/exception_report.hpp"
#include "arude/exec/joining_scope.hpp"
#include "arude/log.hpp"
#include "arude/script/context.hpp"
#include "arude/script/detail/mailbox.hpp"
#include "arude/script/gui_dispatcher.hpp"
#include "arude/script/registry.hpp"
#include "arude/script/script_error.hpp"
#include "arude/script/vfs.hpp"
#include "arude/sigslot/scoped_connection.hpp"
#include "script/detail/context_impl.hpp"
#include "script/detail/guarded.hpp"
#include "script/lib/base_library.hpp"

#include <lauxlib.h>
#include <lua.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <exception>
#include <format>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace arude::script::detail
{
namespace
{

// Where the registry keeps what the bindings share, under names no script can
// reach: scripts never see the registry.
inline constexpr auto records_key = "arude.script.modules";
inline constexpr auto frozen_key = "arude.script.frozen";
inline constexpr auto types_key = "arude.script.types";
inline constexpr auto error_metatable = "arude.error";

// What a module's record holds, by index: the module table itself is empty,
// and its metamethods reach these.
inline constexpr auto record_values = 1;
inline constexpr auto record_getters = 2;
inline constexpr auto record_setters = 3;
inline constexpr auto record_path = 4;

// Lua's reserved words, which cannot be names. global is new in Lua 5.5.
inline constexpr auto reserved_words =
  std::array<std::string_view, 23>{"and",      "break",  "do",     "else", "elseif", "end",   "false", "for",
                                   "function", "global", "goto",   "if",   "in",     "local", "nil",   "not",
                                   "or",       "repeat", "return", "then", "true",   "until", "while"};

///
/// Work run in protected mode, and what it threw.
///
struct protected_work final
{
  ///
  /// The work.
  ///
  protected_body_t body = nullptr;

  ///
  /// What it is given.
  ///
  void* data = nullptr;

  ///
  /// The C++ exception it threw, if it did.
  ///
  std::exception_ptr failure;
};

///
/// Runs the work given as light userdata, keeping a C++ exception it throws
/// for after the protected call, so that it never crosses Lua's frames.
/// \param state The state.
/// \return 0.
///
auto run_work(lua_State* const state) -> int
{
  auto& work = *static_cast<protected_work*>(lua_touserdata(state, 1));
  lua_settop(state, 0);
  try
  {
    work.body(*state, work.data);
  }
  catch(void*) // NOLINT(misc-throw-by-value-catch-by-reference): Lua's own errors are pointers; passed on.
  {
    throw;
  }
  catch(...)
  {
    work.failure = std::current_exception();
  }
  return 0;
}

///
/// Pushes a table the registry keeps, creating it the first time.
/// \param state The state.
/// \param key Its name in the registry.
/// \param mode Its __mode, such as "k" for weak keys, or nullptr.
///
auto push_shared_table(lua_State& state, const char* const key, const char* const mode) -> void
{
  if(lua_getfield(&state, LUA_REGISTRYINDEX, key) == LUA_TTABLE)
  {
    return;
  }
  lua_pop(&state, 1);
  lua_createtable(&state, 0, 0);
  if(mode != nullptr)
  {
    lua_createtable(&state, 0, 1);
    lua_pushstring(&state, mode);
    lua_setfield(&state, -2, "__mode");
    lua_setmetatable(&state, -2);
  }
  lua_pushvalue(&state, -1);
  lua_setfield(&state, LUA_REGISTRYINDEX, key);
}

///
/// Pushes the record of a module.
/// \param state The state.
/// \param module Where the module is on the stack.
/// \return Whether it is a module; if not, nil is pushed.
///
auto push_record(lua_State& state, const int module) -> bool
{
  const auto index = lua_absindex(&state, module);
  push_shared_table(state, records_key, "k");
  lua_pushvalue(&state, index);
  const auto found = lua_rawget(&state, -2) == LUA_TTABLE;
  lua_remove(&state, -2);
  return found;
}

///
/// \param state The state, with a module's record on top.
/// \return The module's path.
///
auto path_in_record(lua_State& state) -> std::string
{
  lua_rawgeti(&state, -1, record_path);
  auto path = std::string{lua_tostring(&state, -1)};
  lua_pop(&state, 1);
  return path;
}

///
/// A module's __index: a member, or the value of a property from its getter.
/// Its upvalues are the module's values and getters.
/// \param state The state: the module and the key.
/// \return 1.
///
auto index_module(lua_State* const state) -> int
{
  lua_settop(state, 2);
  lua_pushvalue(state, 2);
  if(lua_rawget(state, lua_upvalueindex(1)) != LUA_TNIL)
  {
    return 1;
  }
  lua_pop(state, 1);
  lua_pushvalue(state, 2);
  if(lua_rawget(state, lua_upvalueindex(2)) == LUA_TNIL)
  {
    return 1;
  }
  lua_call(state, 0, 1);
  return 1;
}

///
/// A module's __newindex: a property's setter, or an error. Its upvalue is
/// the module's record.
/// \param state The state: the module, the key and the value.
/// \return 0.
///
auto assign_module(lua_State* const state) -> int
{
  lua_settop(state, 3);
  lua_rawgeti(state, lua_upvalueindex(1), record_setters);
  lua_pushvalue(state, 2);
  if(lua_rawget(state, -2) != LUA_TNIL)
  {
    lua_pushvalue(state, 3);
    lua_call(state, 1, 0);
    return 0;
  }
  lua_rawgeti(state, lua_upvalueindex(1), record_getters);
  lua_pushvalue(state, 2);
  const auto property = lua_rawget(state, -2) != LUA_TNIL;
  lua_rawgeti(state, lua_upvalueindex(1), record_path);
  const auto path = std::string_view{lua_tostring(state, -1)};
  const auto key = std::string_view{luaL_tolstring(state, 2, nullptr)};
  const auto message = property ? std::format("{}.{} is read-only", path, key)
                                : std::format("cannot change '{}' in {}, which is read-only", key, path);
  luaL_where(state, 1);
  lua_pushlstring(state, message.data(), message.size());
  lua_concat(state, 2);
  return lua_error(state);
}

///
/// A module's __pairs: its members and the current values of its
/// properties, gathered into a table, which next then walks. Its upvalues are
/// the module's values and getters, and next.
/// \param state The state: the module.
/// \return 3: next, the table and nil.
///
auto pairs_of_module(lua_State* const state) -> int
{
  lua_settop(state, 0);
  lua_createtable(state, 0, 0);
  lua_pushnil(state);
  while(lua_next(state, lua_upvalueindex(1)) != 0)
  {
    lua_pushvalue(state, -2);
    lua_insert(state, -2);
    lua_rawset(state, 1);
  }
  lua_pushnil(state);
  while(lua_next(state, lua_upvalueindex(2)) != 0)
  {
    lua_call(state, 0, 1);
    lua_pushvalue(state, -2);
    lua_insert(state, -2);
    lua_rawset(state, 1);
  }
  lua_pushvalue(state, lua_upvalueindex(3));
  lua_insert(state, 1);
  lua_pushnil(state);
  return 3;
}

///
/// What tostring() makes of an error object: its message. Its argument is
/// the error object.
/// \param state The state.
/// \return 1.
///
auto error_to_string(lua_State* const state) -> int
{
  lua_settop(state, 1);
  lua_pushstring(state, "message");
  lua_rawget(state, 1);
  luaL_tolstring(state, -1, nullptr);
  return 1;
}

///
/// A function's stand-in once it is deprecated: notes the use, then calls the
/// function. Its upvalues are the function and its path.
/// \param state The state, with the arguments.
/// \return What the function returns.
///
auto call_deprecated(lua_State& state) -> int
{
  auto size = std::size_t{0};
  const auto* const path = lua_tolstring(&state, lua_upvalueindex(2), &size);
  note_deprecated_use(state, std::string_view{path, size});
  lua_pushvalue(&state, lua_upvalueindex(1));
  lua_insert(&state, 1);
  lua_call(&state, lua_gettop(&state) - 1, LUA_MULTRET);
  return lua_gettop(&state);
}

///
/// A function's stand-in once one of its arguments is a path: checks the
/// argument, then calls the function. Its upvalues are the function, the
/// argument's position and the access.
/// \param state The state, with the arguments.
/// \return What the function returns.
///
auto call_with_path(lua_State& state) -> int
{
  const auto index = static_cast<int>(lua_tointeger(&state, lua_upvalueindex(2)));
  const auto mode = static_cast<access>(lua_tointeger(&state, lua_upvalueindex(3)));
  auto size = std::size_t{0};
  const auto* const text = lua_type(&state, index) == LUA_TSTRING ? lua_tolstring(&state, index, &size) : nullptr;
  if(text == nullptr)
  {
    return luaL_argerror(&state, index, "a virtual path expected");
  }
  const auto path = std::string_view{text, size};
  const auto files = context::impl_t::owner_of(state).calling_file_system();
  if(!vfs::is_valid_path(path))
  {
    return luaL_argerror(&state, index, "not a valid virtual path");
  }
  if(!files->allows(path, access::read))
  {
    return luaL_argerror(&state, index, "names no mount");
  }
  if(!files->allows(path, mode))
  {
    return luaL_argerror(&state, index, "names a mount that cannot be written");
  }
  lua_pushvalue(&state, lua_upvalueindex(1));
  lua_insert(&state, 1);
  lua_call(&state, lua_gettop(&state) - 1, LUA_MULTRET);
  return lua_gettop(&state);
}

///
/// The stand-in push_guarded() makes: calls the function in its upvalue in
/// this frame, catching what it throws.
/// \param state The state, with the arguments.
/// \return What the function returns.
///
auto call_guarded(lua_State& state) -> int
{
  return lua_tocfunction(&state, lua_upvalueindex(1))(&state);
}

///
/// Replaces a function with a stand-in that has the function as its first
/// upvalue, and the values pushed above as the rest.
/// \param state The state: the table holding the function, then the extra
///        upvalues.
/// \param table Where the table is on the stack.
/// \param name The function's name in it.
/// \param stand_in The stand-in.
/// \param extra How many extra upvalues are on top.
///
auto wrap_function(
  lua_State& state, const int table, const std::string_view name, const lua_CFunction stand_in, const int extra) -> void
{
  const auto index = lua_absindex(&state, table);
  lua_pushlstring(&state, name.data(), name.size());
  lua_rawget(&state, index);
  lua_insert(&state, -(extra + 1));
  lua_pushcclosure(&state, stand_in, extra + 1);
  lua_pushlstring(&state, name.data(), name.size());
  lua_insert(&state, -2);
  lua_rawset(&state, index);
}

///
/// \param state The state.
/// \param table Where a table is on the stack.
/// \param name A key.
/// \return Whether the table holds a function under it.
///
auto holds_function(lua_State& state, const int table, const std::string_view name) -> bool
{
  const auto index = lua_absindex(&state, table);
  lua_pushlstring(&state, name.data(), name.size());
  const auto found = lua_rawget(&state, index) == LUA_TFUNCTION;
  lua_pop(&state, 1);
  return found;
}

///
/// Throws unless a name can be a member, and is free in a module.
/// \param state The state, with the module's record on top.
/// \param name The name.
/// \param check_name Whether it must be a Lua name.
///
auto check_free(lua_State& state, const std::string_view name, const bool check_name) -> void
{
  if(check_name && !is_valid_name(name))
  {
    throw exception_t{std::format("'{}' is not a valid name", name), script_error::invalid_path};
  }
  for(const auto part : {record_values, record_getters})
  {
    lua_rawgeti(&state, -1, part);
    lua_pushlstring(&state, name.data(), name.size());
    const auto taken = lua_rawget(&state, -2) != LUA_TNIL;
    lua_pop(&state, 2);
    if(taken)
    {
      throw exception_t{std::format("{}.{} is bound already", path_in_record(state), name), script_error::invalid_path};
    }
  }
}

///
/// Pushes the record of a module, or throws.
/// \param state The state.
/// \param module Where the module is on the stack.
///
auto push_record_of_module(lua_State& state, const int module) -> void
{
  if(!push_record(state, module))
  {
    throw exception_t{"the table is not a module", script_error::invalid_path};
  }
}

///
/// The before() a bound signal's delivery calls: asks the std::function in
/// its upvalue whether to call the next callback.
/// \param state The calling state.
/// \return 1: the answer.
///
auto ask_before(lua_State& state) -> int
{
  const auto& before = *static_cast<const std::function<bool()>*>(lua_touserdata(&state, lua_upvalueindex(1)));
  lua_pushboolean(&state, before() ? 1 : 0);
  return 1;
}

///
/// The after() a bound signal's delivery calls: hands a callback's result to
/// the std::function in its upvalue.
/// \param state The calling state, with the result as the one argument.
/// \return 0.
///
auto hand_after(lua_State& state) -> int
{
  const auto& after = *static_cast<const std::function<void(lua_State&)>*>(lua_touserdata(&state, lua_upvalueindex(1)));
  lua_settop(&state, 1);
  after(state);
  return 0;
}

} // namespace

///
///
auto registry_of(lua_State& state) -> registry&
{
  return context::impl_t::owner_of(state).bindings();
}

///
///
auto run_protected(lua_State& state, const protected_body_t body, void* const data, const std::source_location loc)
  -> void
{
  const auto top = lua_gettop(&state);
  auto work = protected_work{.body = body, .data = data, .failure = {}};
  lua_pushcfunction(&state, &run_work);
  lua_pushlightuserdata(&state, &work);
  const auto status = lua_pcall(&state, 1, 0, 0);
  if(status != LUA_OK)
  {
    const auto* const text = lua_tostring(&state, -1);
    auto message = std::string{text == nullptr ? "(error object is not a string)" : text};
    lua_settop(&state, top);
    throw exception_t{std::move(message), status == LUA_ERRMEM ? script_error::memory : script_error::runtime, loc};
  }
  lua_settop(&state, top);
  if(work.failure)
  {
    std::rethrow_exception(work.failure);
  }
}

///
///
auto rethrow_for_lua() -> void
{
  try
  {
    throw;
  }
  catch(void*) // NOLINT(misc-throw-by-value-catch-by-reference): Lua's own errors are pointers; passed on.
  {
    throw;
  }
  catch(...)
  {
    throw std::runtime_error{exception_report()};
  }
}

///
///
auto is_valid_name(const std::string_view name) -> bool
{
  const auto letter = [](const char c) -> bool { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
  const auto digit = [](const char c) -> bool { return c >= '0' && c <= '9'; };
  return !name.empty() &&
         letter(name.front()) &&
         std::ranges::all_of(name, [&](const char c) -> bool { return letter(c) || digit(c); }) &&
         !std::ranges::contains(reserved_words, name);
}

///
///
auto lua_string_literal(const std::string_view text) -> std::string
{
  auto result = std::string{};
  result.reserve(text.size() + 2);
  result += '"';
  for(const auto c : text)
  {
    switch(c)
    {
    case '"': result += "\\\""; break;
    case '\\': result += "\\\\"; break;
    case '\n': result += "\\n"; break;
    case '\r': result += "\\r"; break;
    case '\t': result += "\\t"; break;
    default:
      // Three digits always, so that a digit after the escape is not read as
      // part of it.
      if(const auto byte = static_cast<unsigned char>(c); byte < 0x20 || byte == 0x7f)
      {
        std::format_to(std::back_inserter(result), "\\{:03}", byte);
      }
      else
      {
        result += c;
      }
    }
  }
  result += '"';
  return result;
}

///
///
auto push_frozen_set(lua_State& state) -> void
{
  push_shared_table(state, frozen_key, "k");
}

///
///
auto push_internal_table(lua_State& state) -> void
{
  push_shared_table(state, "arude.script.internal", nullptr);
}

///
///
auto push_module(lua_State& state, const std::string_view path) -> void
{
  auto& bindings = registry_of(state);
  lua_rawgeti(&state, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS);
  const auto container = lua_gettop(&state);
  auto in_globals = true;
  auto prefix = std::string{};
  auto rest = path;
  while(true)
  {
    const auto dot = rest.find('.');
    const auto part = rest.substr(0, dot);
    if(!is_valid_name(part))
    {
      throw exception_t{std::format("'{}' is not a valid module path", path), script_error::invalid_path};
    }
    prefix.append(prefix.empty() ? "" : ".").append(part);

    // The table the next part goes in: the globals, or the parent's values.
    if(!in_globals)
    {
      push_record_of_module(state, container);
      lua_rawgeti(&state, -1, record_values);
      lua_replace(&state, container);
      lua_pop(&state, 1);
    }
    lua_pushlstring(&state, part.data(), part.size());
    if(lua_rawget(&state, container) == LUA_TNIL)
    {
      lua_pop(&state, 1);
      push_sealed_table(state, prefix);
      lua_pushlstring(&state, part.data(), part.size());
      lua_pushvalue(&state, -2);
      lua_rawset(&state, container);
      bindings.add(descriptor{.path = prefix, .kind = element_kind::module});
    }
    else if(!push_record(state, -1))
    {
      throw exception_t{
        std::format("'{}' is taken by something that is not a module", prefix), script_error::invalid_path};
    }
    else
    {
      lua_pop(&state, 1);
    }
    lua_replace(&state, container);
    in_globals = false;
    if(dot == std::string_view::npos)
    {
      return;
    }
    rest.remove_prefix(dot + 1);
  }
}

///
///
auto push_sealed_table(lua_State& state, const std::string_view path) -> void
{
  lua_createtable(&state, 0, 0);
  const auto module = lua_gettop(&state);

  lua_createtable(&state, 4, 0);
  const auto record = lua_gettop(&state);
  for(const auto part : {record_values, record_getters, record_setters})
  {
    lua_createtable(&state, 0, 0);
    lua_rawseti(&state, record, part);
  }
  lua_pushlstring(&state, path.data(), path.size());
  lua_rawseti(&state, record, record_path);

  lua_createtable(&state, 0, 5);
  lua_rawgeti(&state, record, record_values);
  lua_rawgeti(&state, record, record_getters);
  lua_pushcclosure(&state, &index_module, 2);
  lua_setfield(&state, -2, "__index");
  lua_pushvalue(&state, record);
  lua_pushcclosure(&state, &assign_module, 1);
  lua_setfield(&state, -2, "__newindex");
  lua_rawgeti(&state, record, record_values);
  lua_rawgeti(&state, record, record_getters);
  lua_rawgeti(&state, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS);
  lua_getfield(&state, -1, "next");
  lua_remove(&state, -2);
  lua_pushcclosure(&state, &pairs_of_module, 3);
  lua_setfield(&state, -2, "__pairs");
  lua_pushboolean(&state, 0);
  lua_setfield(&state, -2, "__metatable");
  lua_pushlstring(&state, path.data(), path.size());
  lua_setfield(&state, -2, "__name");
  lua_setmetatable(&state, module);

  push_shared_table(state, records_key, "k");
  lua_pushvalue(&state, module);
  lua_pushvalue(&state, record);
  lua_rawset(&state, -3);
  lua_pop(&state, 2);

  // Read-only like every other shared table: rawset() refuses it, and the
  // prelude's freeze leaves it as it is.
  push_frozen_set(state);
  lua_pushvalue(&state, module);
  lua_pushboolean(&state, 1);
  lua_rawset(&state, -3);
  lua_pop(&state, 1);
}

///
///
auto push_module_values(lua_State& state, const int module) -> void
{
  push_record_of_module(state, module);
  lua_rawgeti(&state, -1, record_values);
  lua_remove(&state, -2);
}

///
///
auto add_member(lua_State& state, const int module, const std::string_view name, const bool check_name) -> void
{
  push_record_of_module(state, module);
  check_free(state, name, check_name);
  lua_rawgeti(&state, -1, record_values);
  lua_pushlstring(&state, name.data(), name.size());
  lua_pushvalue(&state, -4);
  lua_rawset(&state, -3);
  lua_pop(&state, 3);
}

///
///
auto add_property(lua_State& state, const int module, const std::string_view name, const bool writable) -> void
{
  const auto values = writable ? 2 : 1;
  const auto first = lua_gettop(&state) - values + 1;
  push_record_of_module(state, module);
  check_free(state, name, true);
  lua_rawgeti(&state, -1, record_getters);
  lua_pushlstring(&state, name.data(), name.size());
  lua_pushvalue(&state, first);
  lua_rawset(&state, -3);
  lua_pop(&state, 1);
  if(writable)
  {
    lua_rawgeti(&state, -1, record_setters);
    lua_pushlstring(&state, name.data(), name.size());
    lua_pushvalue(&state, first + 1);
    lua_rawset(&state, -3);
    lua_pop(&state, 1);
  }
  lua_settop(&state, first - 1);
}

///
///
auto push_guarded(lua_State& state, const lua_CFunction function) -> void
{
  lua_pushcfunction(&state, function);
  lua_pushcclosure(&state, &guarded<&call_guarded>, 1);
}

///
///
auto deprecate_member(lua_State& state, const int module, const std::string_view name, const std::string_view path)
  -> void
{
  push_record_of_module(state, module);
  lua_rawgeti(&state, -1, record_values);
  if(holds_function(state, -1, name))
  {
    lua_pushlstring(&state, path.data(), path.size());
    wrap_function(state, -2, name, &guarded<&call_deprecated>, 1);
    lua_pop(&state, 2);
    return;
  }
  lua_pop(&state, 1);
  for(const auto part : {record_getters, record_setters})
  {
    lua_rawgeti(&state, -1, part);
    if(holds_function(state, -1, name))
    {
      lua_pushlstring(&state, path.data(), path.size());
      wrap_function(state, -2, name, &guarded<&call_deprecated>, 1);
    }
    lua_pop(&state, 1);
  }
  lua_pop(&state, 1);
}

///
///
auto note_deprecated_use(lua_State& state, const std::string_view path) -> void
{
  auto& bindings = registry_of(state);
  const auto* const element = bindings.find(path);
  if(element == nullptr || !element->deprecated)
  {
    return;
  }
  const auto& [removed_at, replacement] = *element->deprecated;
  auto where = caller_location(state);
  const auto suffix = where.empty() ? std::string{} : std::format(" ({})", where);
  if(bindings.note_deprecated_use(path, removed_at, std::move(where)))
  {
    ARUDE_LOGW(
      "lua",
      "[deprecated] {} is deprecated and will be removed at API {}{}{}",
      path,
      removed_at,
      replacement.empty() ? std::string{} : std::format("; use {}", replacement),
      suffix);
  }
}

///
///
auto check_path_argument(
  lua_State& state, const int module, const std::string_view name, const int index, const access mode) -> void
{
  push_record_of_module(state, module);
  lua_rawgeti(&state, -1, record_values);
  if(!holds_function(state, -1, name))
  {
    throw exception_t{
      std::format("{}.{} is not a function, so it has no path to check", path_in_record(state), name),
      script_error::invalid_path};
  }
  lua_pushinteger(&state, index);
  lua_pushinteger(&state, static_cast<lua_Integer>(mode));
  wrap_function(state, -3, name, &guarded<&call_with_path>, 2);
  lua_pop(&state, 2);
}

///
///
auto push_type_table(lua_State& state) -> void
{
  push_shared_table(state, types_key, nullptr);
}

///
///
auto apply_params(descriptor& element, const std::vector<std::string_view>& names) -> void
{
  auto index = std::size_t{0};
  for(const auto name : names)
  {
    if(name == "...")
    {
      element.variadic = true;
      continue;
    }
    const auto colon = name.find(':');
    auto plain = name.substr(0, colon);
    while(plain.ends_with(' '))
    {
      plain.remove_suffix(1);
    }
    if(!is_valid_name(plain))
    {
      throw exception_t{
        std::format("'{}' is not a valid parameter name for {}", plain, element.path), script_error::invalid_path};
    }
    if(index == element.parameters.size())
    {
      if(colon == std::string_view::npos && !element.parameters.empty())
      {
        throw exception_t{
          std::format("{} has {} parameters, and more names were given", element.path, element.parameters.size()),
          script_error::invalid_path};
      }
      element.parameters.emplace_back();
    }
    auto& target = element.parameters.at(index);
    target.name = plain;
    if(colon != std::string_view::npos)
    {
      auto type = name.substr(colon + 1);
      while(type.starts_with(' '))
      {
        type.remove_prefix(1);
      }
      target.type = type;
    }
    else if(target.type.empty())
    {
      target.type = "any";
    }
    ++index;
  }
}

///
///
auto push_error(lua_State& state, const std::string_view code, const std::string_view message) -> void
{
  lua_createtable(&state, 0, 2);
  lua_pushlstring(&state, code.data(), code.size());
  lua_setfield(&state, -2, "code");
  lua_pushlstring(&state, message.data(), message.size());
  lua_setfield(&state, -2, "message");
  if(luaL_newmetatable(&state, error_metatable) != 0)
  {
    lua_pushcfunction(&state, &error_to_string);
    lua_setfield(&state, -2, "__tostring");
  }
  lua_setmetatable(&state, -2);
}

///
///
auto log_failure(const std::string_view what) -> void
{
  log(log_level::error, "arude.script", std::format("{} failed: {}", what, exception_report()));
}

///
///
auto create_bound_signal(
  lua_State& state,
  const std::string_view module_path,
  const std::string_view name,
  const std::function<void(lua_State&)>& push_emit,
  const std::source_location loc) -> int
{
  auto deliver = LUA_NOREF;
  protect(
    state,
    [&](lua_State& protected_state) -> void
    {
      const auto sigs_path = std::format("{}.sigs", module_path);
      push_module(protected_state, sigs_path);
      const auto sigs = lua_gettop(&protected_state);
      push_internal_table(protected_state);
      lua_getfield(&protected_state, -1, "create_signal");
      const auto path = std::format("{}.{}", sigs_path, name);
      lua_pushlstring(&protected_state, path.data(), path.size());
      if(push_emit)
      {
        push_emit(protected_state);
      }
      else
      {
        lua_pushnil(&protected_state);
      }
      lua_call(&protected_state, 2, 2);
      deliver = luaL_ref(&protected_state, LUA_REGISTRYINDEX);
      add_member(protected_state, sigs, name);
    },
    loc);
  return deliver;
}

///
///
auto call_isolated(lua_State& state, const std::string_view where, const std::function<void(lua_State&)>& body) -> bool
{
  auto& owner = context::impl_t::owner_of(state);
  owner.enter();
  auto failure = std::string{};
  try
  {
    protect(
      state, [&body](lua_State& protected_state) -> void { body(protected_state); }, std::source_location::current());
  }
  catch(...)
  {
    failure = exception_report();
  }
  const auto timed_out = owner.leave();
  if(failure.empty())
  {
    return true;
  }
  owner.report_failure(where, timed_out ? std::string_view{"script ran too long"} : failure);
  return false;
}

///
///
auto deliver_signal(
  lua_State& state,
  const int deliver,
  const std::string_view path,
  const std::function<int(lua_State&)>& push_arguments,
  std::function<bool()>* const before,
  std::function<void(lua_State&)>* const after) -> void
{
  std::ignore = call_isolated(
    state,
    std::format("The delivery of {}", path),
    [&](lua_State& protected_state) -> void
    {
      lua_rawgeti(&protected_state, LUA_REGISTRYINDEX, deliver);
      // Each function outlives the call, and the delivery never keeps the
      // closure, so a light userdata is safe.
      const auto push_step = [&protected_state](void* const function, const lua_CFunction call) -> void
      {
        if(function == nullptr)
        {
          lua_pushnil(&protected_state);
          return;
        }
        lua_pushlightuserdata(&protected_state, function);
        lua_pushcclosure(&protected_state, call, 1);
      };
      push_step(before, &guarded<&ask_before>);
      push_step(after, &guarded<&hand_after>);
      const auto arguments = push_arguments(protected_state);
      lua_call(&protected_state, arguments + 2, 0);
    });
}

///
///
auto deprecate_signal(
  lua_State& state, const std::string_view module_path, const std::string_view name, const std::source_location loc)
  -> void
{
  protect(
    state,
    [&](lua_State& protected_state) -> void
    {
      push_module(protected_state, std::format("{}.sigs", module_path));
      lua_pushlstring(&protected_state, name.data(), name.size());
      lua_gettable(&protected_state, -2);
      push_internal_table(protected_state);
      lua_getfield(&protected_state, -1, "deprecate_signal");
      lua_pushvalue(&protected_state, -3);
      lua_call(&protected_state, 1, 0);
    },
    loc);
}

///
///
auto report_failure(lua_State& state, const std::string_view where, const std::string_view message) -> void
{
  context::impl_t::owner_of(state).report_failure(where, message);
}

///
///
auto keep_connection(lua_State& state, sigslot::scoped_connection connection) -> void
{
  context::impl_t::owner_of(state).keep(std::move(connection));
}

///
///
auto route_emission(const mailbox& box, const bool waits, const std::string_view path) -> signal_route
{
  if(box.is_core_thread())
  {
    return signal_route::direct;
  }
  if(const auto* const gui = box.gui(); waits && gui != nullptr && gui->is_gui_thread())
  {
    // Waiting here would freeze the interface for as long as a script takes,
    // and deadlock outright if a callback reaches back to the GUI thread.
    log(
      log_level::error,
      "lua",
      std::format("{} was emitted on the GUI thread, where it cannot wait; its Lua callbacks were not called", path));
    return signal_route::refuse;
  }
  return signal_route::post;
}

///
///
auto note_signal_timeout(const std::string_view path, const std::chrono::milliseconds limit) -> void
{
  log(
    log_level::warn,
    "lua",
    std::format("{} gave up waiting for its Lua callbacks after {}; the rest were skipped", path, limit));
}

///
///
auto signal_wait::wait(const std::optional<std::chrono::milliseconds> limit) -> bool
{
  auto lock = std::unique_lock{mutex_};
  if(limit)
  {
    finished_.wait_for(lock, *limit, [this] -> bool { return done_; });
  }
  else
  {
    finished_.wait(lock, [this] -> bool { return done_; });
  }
  expired_ = !done_;
  return done_;
}

///
///
auto signal_wait::expired() const -> bool
{
  const auto lock = std::scoped_lock{mutex_};
  return expired_;
}

///
///
auto signal_wait::finish() -> void
{
  {
    const auto lock = std::scoped_lock{mutex_};
    done_ = true;
  }
  finished_.notify_all();
}

///
///
wait_finisher::wait_finisher(std::shared_ptr<signal_wait> wait)
  : wait_{std::move(wait)}
{
}

///
///
wait_finisher::~wait_finisher()
{
  if(wait_)
  {
    wait_->finish();
  }
}

///
///
auto operation_scope(lua_State& state) -> exec::joining_scope&
{
  return context::impl_t::owner_of(state).operations();
}

///
///
auto create_operation(lua_State& state) -> int
{
  push_internal_table(state);
  lua_getfield(&state, -1, "scheduler");
  lua_getfield(&state, -1, "create_operation");
  lua_call(&state, 0, 2);
  const auto complete = luaL_ref(&state, LUA_REGISTRYINDEX);
  lua_replace(&state, -3);
  lua_pop(&state, 1);
  return complete;
}

///
///
operation_completer::operation_completer(lua_State& state, const int complete)
  : mailbox_{mailbox_of(state)}
  , complete_{complete}
{
}

///
///
auto operation_completer::succeed(push_results_t push) const -> void
{
  post(true, std::move(push));
}

///
///
auto operation_completer::fail(std::string message) const -> void
{
  post(
    false,
    [message = std::move(message)](lua_State& state) -> int
    {
      lua_pushlstring(&state, message.data(), message.size());
      return 1;
    });
}

///
///
auto operation_completer::post(const bool ok, push_results_t push) const -> void
{
  const auto box = mailbox_.lock();
  if(!box)
  {
    return;
  }
  std::ignore = box->post(
    [complete = complete_, ok, push = std::move(push)](lua_State& state) mutable -> void
    {
      std::ignore = call_isolated(
        state,
        "The completion of an operation",
        [complete, ok, &push](lua_State& protected_state) -> void
        {
          lua_rawgeti(&protected_state, LUA_REGISTRYINDEX, complete);
          lua_pushboolean(&protected_state, ok ? 1 : 0);
          const auto results = push(protected_state);
          lua_call(&protected_state, results + 1, 0);
        });
      luaL_unref(&state, LUA_REGISTRYINDEX, complete);
    });
}

} // namespace arude::script::detail
