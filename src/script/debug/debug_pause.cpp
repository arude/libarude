///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "script/debug/debug_pause.hpp"

#include "arude/script/context.hpp"
#include "script/debug/chunk_location.hpp"
#include "script/detail/context_impl.hpp"
#include "script/detail/guarded.hpp"

#include <lauxlib.h>
#include <lua.h>
#include <LuaBridge/detail/ClassInfo.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <expected>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace arude::script::detail
{
namespace
{

// How much of a string a variable shows.
inline constexpr auto max_shown_string = std::size_t{256};

///
/// \param state A state.
/// \param index An index on it, holding a string or a number.
/// \return Its text, copied; a number is not converted in place.
///
auto text_at(lua_State& state, const int index) -> std::string
{
  lua_pushvalue(&state, index);
  auto size = std::size_t{0};
  const auto* const text = lua_tolstring(&state, -1, &size);
  auto result = text == nullptr ? std::string{} : std::string{text, size};
  lua_pop(&state, 1);
  return result;
}

///
/// Raises an error with a message.
/// \param state The thread.
/// \param message The message.
/// \return Nothing; it does not return.
///
auto raise(lua_State& state, const std::string_view message) -> int
{
  lua_pushlstring(&state, message.data(), message.size());
  return lua_error(&state);
}

///
/// \param name A string.
/// \return Whether Lua would take it as a name after a dot.
///
auto is_identifier(const std::string_view name) -> bool
{
  const auto is_start = [](const char letter) -> bool
  { return (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z') || letter == '_'; };
  const auto is_part = [&is_start](const char letter) -> bool
  { return is_start(letter) || (letter >= '0' && letter <= '9'); };
  return !name.empty() && is_start(name.front()) && std::ranges::all_of(name, is_part);
}

///
/// \param text A string's bytes.
/// \return It quoted and escaped as Lua would write it, cut short if it is
///         long.
///
auto lua_quoted(const std::string_view text) -> std::string
{
  auto result = std::string{"\""};
  for(const auto letter : text.substr(0, max_shown_string))
  {
    switch(letter)
    {
    case '"': result.append("\\\""); break;
    case '\\': result.append("\\\\"); break;
    case '\n': result.append("\\n"); break;
    case '\r': result.append("\\r"); break;
    case '\t': result.append("\\t"); break;
    default:
      if(static_cast<unsigned char>(letter) < 0x20 || letter == '\x7f')
      {
        result.append(std::format("\\{}", static_cast<unsigned int>(static_cast<unsigned char>(letter))));
      }
      else
      {
        result.push_back(letter);
      }
    }
  }
  result.push_back('"');
  if(text.size() > max_shown_string)
  {
    result.append("…");
  }
  return result;
}

///
/// Finds the innermost local of a frame with a name.
/// \param state The thread.
/// \param frame The frame, from lua_getstack().
/// \param name The name.
/// \return Its index for lua_getlocal(); 0 if there is none.
///
auto find_local(lua_State& state, const lua_Debug& frame, const std::string_view name) -> int
{
  auto found = 0;
  for(auto index = 1;; ++index)
  {
    const auto* const local = lua_getlocal(&state, &frame, index);
    if(local == nullptr)
    {
      return found;
    }
    lua_pop(&state, 1);
    if(name == local)
    {
      found = index;
    }
  }
}

///
/// Finds an upvalue of a function by name.
/// \param state The thread.
/// \param function The function's index.
/// \param name The name.
/// \return Its index for lua_getupvalue(); 0 if there is none.
///
auto find_upvalue(lua_State& state, const int function, const std::string_view name) -> int
{
  for(auto index = 1;; ++index)
  {
    const auto* const upvalue = lua_getupvalue(&state, function, index);
    if(upvalue == nullptr)
    {
      return 0;
    }
    lua_pop(&state, 1);
    if(name == upvalue)
    {
      return index;
    }
  }
}

///
/// Pushes a frame's own _ENV: a local, or its function's upvalue.
/// \param state The thread.
/// \param level The frame's level.
/// \return Whether it has one; nothing is pushed if not.
///
auto push_own_environment(lua_State& state, const int level) -> bool
{
  auto frame = lua_Debug{};
  if(lua_getstack(&state, level, &frame) == 0)
  {
    return false;
  }
  if(const auto local = find_local(state, frame, "_ENV"); local != 0)
  {
    lua_getlocal(&state, &frame, local);
    return true;
  }
  lua_getinfo(&state, "f", &frame);
  const auto function = lua_gettop(&state);
  if(const auto upvalue = find_upvalue(state, function, "_ENV"); upvalue != 0)
  {
    lua_getupvalue(&state, function, upvalue);
    lua_remove(&state, function);
    return true;
  }
  lua_pop(&state, 1);
  return false;
}

///
/// Pushes the environment a frame's code sees. A function that names no
/// global has no _ENV of its own, so the nearest caller's stands in for it,
/// which is its chunk's as a rule; failing that, the scripts' environment.
/// \param state The thread.
/// \param level The frame's level.
/// \return Whether there was one; nothing is pushed if not.
///
auto push_environment_of(lua_State& state, const int level) -> bool
{
  auto frame = lua_Debug{};
  for(auto outer = level; lua_getstack(&state, outer, &frame) != 0; ++outer)
  {
    if(push_own_environment(state, outer))
    {
      return true;
    }
  }
  auto& owner = context::impl_t::owner_of(state);
  auto& main = owner.state();
  if(lua_checkstack(&main, 1) == 0)
  {
    return false;
  }
  owner.push_environment();
  if(&main != &state)
  {
    lua_xmove(&main, &state, 1);
  }
  return true;
}

///
/// Adds the names of a LuaBridge3 class's properties, its own and its
/// bases', from the getter tables in its metatable.
/// \param state The state, with the metatable on top, where it stays.
/// \param names Where the names go.
///
auto add_property_names(lua_State& state, std::vector<std::string>& names) -> void
{
  const auto metatable = lua_gettop(&state);
  const auto add_from = [&state, &names](const int table) -> void
  {
    if(lua_rawgetp(&state, table, luabridge::detail::getPropgetKey()) == LUA_TTABLE)
    {
      lua_pushnil(&state);
      while(lua_next(&state, -2) != 0)
      {
        lua_pop(&state, 1);
        if(lua_type(&state, -1) == LUA_TSTRING)
        {
          auto name = text_at(state, -1);
          if(std::ranges::find(names, name) == names.end())
          {
            names.push_back(std::move(name));
          }
        }
      }
    }
    lua_pop(&state, 1);
  };
  add_from(metatable);
  if(lua_rawgetp(&state, metatable, luabridge::detail::getParentKey()) == LUA_TTABLE)
  {
    const auto parents = lua_gettop(&state);
    const auto count = static_cast<lua_Integer>(lua_rawlen(&state, parents));
    for(auto index = lua_Integer{1}; index <= count; ++index)
    {
      if(lua_rawgeti(&state, parents, index) == LUA_TTABLE)
      {
        add_from(lua_gettop(&state));
      }
      lua_pop(&state, 1);
    }
  }
  lua_pop(&state, 1);
}

///
/// value[key], as a script would write it: index_field(value, key).
/// \param state The state.
/// \return 1.
///
auto index_field(lua_State& state) -> int
{
  lua_settop(&state, 2);
  lua_gettable(&state, 1);
  return 1;
}

///
/// value[key] = new, then value[key] read back, as a script would write it:
/// assign_field(value, key, new).
/// \param state The state.
/// \return 1: the value read back.
///
auto assign_field(lua_State& state) -> int
{
  lua_settop(&state, 3);
  lua_pushvalue(&state, 2);
  lua_insert(&state, 3);
  lua_settable(&state, 1);
  lua_gettable(&state, 1);
  return 1;
}

///
/// tostring(value), with its __tostring: tostring_value(value).
/// \param state The state.
/// \return 1.
///
auto tostring_value(lua_State& state) -> int
{
  luaL_tolstring(&state, 1, nullptr);
  return 1;
}

///
/// A value's children, as pairs() gives them, or for a bound object its
/// properties: collect_children(value) gives a table holding key, value,
/// key, value, and so on.
/// \param state The state.
/// \return 1.
///
auto collect_children(lua_State& state) -> int
{
  lua_settop(&state, 1);
  lua_createtable(&state, 0, 0);
  const auto out = lua_gettop(&state);
  auto count = lua_Integer{0};
  const auto limit = static_cast<lua_Integer>(debug_pause::max_children) * 2;
  // The key at -2 and the value at -1, both taken.
  const auto add = [&state, &count, out] -> void
  {
    lua_rawseti(&state, out, count + 2);
    lua_rawseti(&state, out, count + 1);
    count += 2;
  };

  if(luaL_getmetafield(&state, 1, "__pairs") != LUA_TNIL)
  {
    lua_pushvalue(&state, 1);
    lua_call(&state, 1, 3);
    const auto next = out + 1;
    while(count < limit)
    {
      lua_pushvalue(&state, next);
      lua_pushvalue(&state, next + 1);
      lua_pushvalue(&state, next + 2);
      lua_call(&state, 2, 2);
      if(lua_isnil(&state, -2))
      {
        break;
      }
      lua_pushvalue(&state, -2);
      lua_replace(&state, next + 2);
      add();
    }
  }
  else if(lua_type(&state, 1) == LUA_TTABLE)
  {
    lua_pushnil(&state);
    while(count < limit && lua_next(&state, 1) != 0)
    {
      lua_pushvalue(&state, -2);
      lua_insert(&state, -2);
      add();
    }
  }
  else if(lua_type(&state, 1) == LUA_TUSERDATA && lua_getmetatable(&state, 1) != 0)
  {
    auto names = std::vector<std::string>{};
    add_property_names(state, names);
    std::ranges::sort(names);
    for(const auto& name : names)
    {
      lua_pushlstring(&state, name.data(), name.size());
      lua_pushcfunction(&state, &guarded<&index_field>);
      lua_pushvalue(&state, 1);
      lua_pushvalue(&state, -3);
      // One getter that fails shows its error, rather than hiding the rest.
      if(lua_pcall(&state, 2, 1, 0) != LUA_OK)
      {
        const auto message = std::format("<error: {}>", text_at(state, -1));
        lua_pop(&state, 1);
        lua_pushlstring(&state, message.data(), message.size());
      }
      add();
    }
  }
  lua_settop(&state, out);
  return 1;
}

///
/// A frame's variables seen as globals, for evaluate(): the __index of the
/// environment an expression runs in. Its upvalues are the pause and the
/// frame's level; it runs on the evaluation's thread and reads the held one.
/// \param state The evaluation's thread: the environment and the key.
/// \return 1.
///
auto index_frame(lua_State& state) -> int
{
  const auto& pause = *static_cast<debug_pause*>(lua_touserdata(&state, lua_upvalueindex(1)));
  const auto level = static_cast<int>(lua_tointeger(&state, lua_upvalueindex(2)));
  auto& held = pause.thread();
  if(lua_checkstack(&held, 3) == 0)
  {
    return raise(state, "no room to evaluate in");
  }
  auto frame = lua_Debug{};
  if(lua_type(&state, 2) == LUA_TSTRING && lua_getstack(&held, level, &frame) != 0)
  {
    const auto name = text_at(state, 2);
    if(const auto local = find_local(held, frame, name); local != 0)
    {
      lua_getlocal(&held, &frame, local);
      lua_xmove(&held, &state, 1);
      return 1;
    }
    lua_getinfo(&held, "f", &frame);
    const auto function = lua_gettop(&held);
    if(const auto upvalue = find_upvalue(held, function, name); upvalue != 0)
    {
      lua_getupvalue(&held, function, upvalue);
      lua_remove(&held, function);
      lua_xmove(&held, &state, 1);
      return 1;
    }
    lua_pop(&held, 1);
  }
  if(!push_environment_of(held, level))
  {
    lua_pushnil(&state);
    return 1;
  }
  lua_xmove(&held, &state, 1);
  lua_pushvalue(&state, 2);
  lua_gettable(&state, -2);
  return 1;
}

///
/// The __newindex beside index_frame(): assigns a local or an upvalue of the
/// frame if it has one by the name, and the frame's globals otherwise.
/// \param state The evaluation's thread: the environment, key and value.
/// \return 0.
///
auto assign_frame(lua_State& state) -> int
{
  const auto& pause = *static_cast<debug_pause*>(lua_touserdata(&state, lua_upvalueindex(1)));
  const auto level = static_cast<int>(lua_tointeger(&state, lua_upvalueindex(2)));
  auto& held = pause.thread();
  if(lua_checkstack(&held, 3) == 0)
  {
    return raise(state, "no room to evaluate in");
  }
  lua_settop(&state, 3);
  auto frame = lua_Debug{};
  if(lua_type(&state, 2) == LUA_TSTRING && lua_getstack(&held, level, &frame) != 0)
  {
    const auto name = text_at(state, 2);
    if(const auto local = find_local(held, frame, name); local != 0)
    {
      lua_xmove(&state, &held, 1);
      lua_setlocal(&held, &frame, local);
      return 0;
    }
    lua_getinfo(&held, "f", &frame);
    const auto function = lua_gettop(&held);
    if(const auto upvalue = find_upvalue(held, function, name); upvalue != 0)
    {
      lua_xmove(&state, &held, 1);
      lua_setupvalue(&held, function, upvalue);
      lua_pop(&held, 1);
      return 0;
    }
    lua_pop(&held, 1);
  }
  if(!push_environment_of(held, level))
  {
    return raise(state, "the frame has no globals to assign");
  }
  lua_xmove(&held, &state, 1);
  lua_insert(&state, 2);
  lua_settable(&state, 2);
  return 0;
}

///
/// The key a child was listed under, from its name.
/// \param state Where the key is pushed.
/// \param name The name: a Lua name, [integer], or ["string"] without escapes.
/// \return Whether it was understood; nothing is pushed if not.
///
auto push_key(lua_State& state, const std::string_view name) -> bool
{
  if(is_identifier(name))
  {
    lua_pushlstring(&state, name.data(), name.size());
    return true;
  }
  if(name.size() < 3 || name.front() != '[' || name.back() != ']')
  {
    return false;
  }
  const auto inner = name.substr(1, name.size() - 2);
  if(inner.size() >= 2 && inner.front() == '"' && inner.back() == '"' && !inner.contains('\\'))
  {
    lua_pushlstring(&state, inner.data() + 1, inner.size() - 2);
    return true;
  }
  auto value = lua_Integer{0};
  if(const auto [rest, error] = std::from_chars(inner.data(), inner.data() + inner.size(), value);
     error == std::errc{} && rest == inner.data() + inner.size())
  {
    lua_pushinteger(&state, value);
    return true;
  }
  return false;
}

///
/// One child before it is written out: how it sorts, and where it is.
///
struct child_entry final
{
  int rank = 0;             ///< 0 for the sequence, 1 other numbers, 2 names, 3 the rest.
  double number = 0.0;      ///< The key, for ranks 0 and 1.
  std::string name;         ///< The key written out.
  lua_Integer position = 0; ///< The key's position in the collected table.
};

///
/// Says how a key sorts, and writes it out.
/// \param pause The pause, with the key on top of its thread.
/// \param sequence How long the table's sequence is.
/// \return The child, its position not yet set.
///
auto key_entry(debug_pause& pause, const lua_Integer sequence) -> child_entry
{
  auto& state = pause.thread();
  auto entry = child_entry{};
  if(lua_isinteger(&state, -1) != 0)
  {
    const auto key = lua_tointeger(&state, -1);
    entry.rank = key >= 1 && key <= sequence ? 0 : 1;
    entry.number = static_cast<double>(key);
    entry.name = std::format("[{}]", key);
  }
  else if(lua_type(&state, -1) == LUA_TNUMBER)
  {
    entry.rank = 1;
    entry.number = lua_tonumber(&state, -1);
    entry.name = std::format("[{}]", text_at(state, -1));
  }
  else if(lua_type(&state, -1) == LUA_TSTRING)
  {
    entry.rank = 2;
    const auto key = text_at(state, -1);
    entry.name = is_identifier(key) ? key : std::format("[{}]", lua_quoted(key));
  }
  else
  {
    entry.rank = 3;
    entry.name = std::format("[{}]", pause.describe(-1));
  }
  return entry;
}

} // namespace

///
///
debug_pause::debug_pause(lua_State& thread, const int base, evaluation_clock& clock)
  : thread_{&thread}
  , base_{base}
  , clock_{&clock}
{
}

///
///
debug_pause::~debug_pause() noexcept
{
  luaL_unref(thread_, LUA_REGISTRYINDEX, values_);
}

///
///
auto debug_pause::thread() const -> lua_State&
{
  return *thread_;
}

///
///
auto debug_pause::base() const -> int
{
  return base_;
}

///
///
auto debug_pause::frames() -> std::vector<debug_frame>
{
  auto& state = *thread_;
  auto result = std::vector<debug_frame>{};
  auto frame = lua_Debug{};
  for(auto level = base_; lua_getstack(&state, level, &frame) != 0; ++level)
  {
    lua_getinfo(&state, "Sln", &frame);
    const auto what = std::string_view{frame.what};
    auto name = std::string{frame.name == nullptr ? "" : frame.name};
    // Named as Lua's own tracebacks name a function called without one, such
    // as through a tail call.
    if(name.empty() && what == "main")
    {
      name = "main chunk";
    }
    else if(name.empty() && what == "C")
    {
      name = "[C]";
    }
    else if(name.empty())
    {
      name = std::format("function <{}:{}>", static_cast<const char*>(frame.short_src), frame.linedefined);
    }
    result.push_back(
      debug_frame{
        .name = std::move(name),
        .source = what == "C" ? std::string{}
              : std::string{frame.source, frame.srclen},
        .line = frame.currentline < 0 ? 0 : frame.currentline
    });
  }
  return result;
}

///
///
auto debug_pause::scopes(const int frame) -> std::vector<debug_scope>
{
  auto& state = *thread_;
  const auto level = base_ + frame;
  auto info = lua_Debug{};
  if(frame < 0 || lua_getstack(&state, level, &info) == 0)
  {
    return {};
  }
  luaL_checkstack(&state, 4, nullptr);
  lua_getinfo(&state, "Su", &info);
  auto result = std::vector<debug_scope>{};
  lua_pushnil(&state);
  result.push_back(debug_scope{.name = "Locals", .reference = add_container(container_kind::locals, level)});
  if(info.nups > 0)
  {
    result.push_back(debug_scope{.name = "Upvalues", .reference = add_container(container_kind::upvalues, level)});
  }
  lua_pop(&state, 1);
  if(push_environment_of(state, level))
  {
    const auto location = locate_chunk(std::string_view{info.source, info.srclen});
    const auto* const name = location && !location->owner.empty() ? "Addon" : "Globals";
    result.push_back(debug_scope{.name = name, .reference = add_container(container_kind::value, 0)});
    // What the environment reads through to, the base library and the host's
    // modules, which every script shares; a module such as player is there.
    if(lua_getmetatable(&state, -1) != 0)
    {
      lua_pushliteral(&state, "__index");
      if(lua_rawget(&state, -2) == LUA_TTABLE)
      {
        result.push_back(debug_scope{.name = "Shared", .reference = add_container(container_kind::value, 0)});
      }
      lua_pop(&state, 2);
    }
    lua_pop(&state, 1);
  }
  return result;
}

///
///
auto debug_pause::variables(
  const int reference, const variable_filter filter, const std::size_t start, const std::size_t count)
  -> std::vector<debug_variable>
{
  if(reference < 1 || static_cast<std::size_t>(reference) > containers_.size())
  {
    return {};
  }
  const auto place = containers_.at(static_cast<std::size_t>(reference) - 1);
  if(place.kind == container_kind::value)
  {
    return children(reference, filter, start, count);
  }

  auto& state = *thread_;
  luaL_checkstack(&state, 4, nullptr);
  auto frame = lua_Debug{};
  if(lua_getstack(&state, place.level, &frame) == 0)
  {
    return {};
  }
  auto result = std::vector<debug_variable>{};
  if(place.kind == container_kind::locals)
  {
    for(auto index = 1;; ++index)
    {
      const auto* const name = lua_getlocal(&state, &frame, index);
      if(name == nullptr)
      {
        break;
      }
      // Lua's own temporaries, such as "(for state)", are not the script's.
      if(name[0] != '(')
      {
        result.push_back(make_variable(name));
      }
      lua_pop(&state, 1);
    }
  }
  else
  {
    lua_getinfo(&state, "f", &frame);
    const auto function = lua_gettop(&state);
    for(auto index = 1;; ++index)
    {
      const auto* const name = lua_getupvalue(&state, function, index);
      if(name == nullptr)
      {
        break;
      }
      // _ENV is the frame's globals, a scope of its own.
      if(std::string_view{name} != "_ENV")
      {
        result.push_back(make_variable(name));
      }
      lua_pop(&state, 1);
    }
    lua_pop(&state, 1);
  }
  return result;
}

///
///
auto debug_pause::evaluate(const int frame, const std::string_view expression)
  -> std::expected<debug_variable, std::string>
{
  auto& state = *thread_;
  const auto count = evaluate_to_stack(frame, expression, LUA_MULTRET);
  if(!count)
  {
    return std::unexpected{count.error()};
  }
  auto result = debug_variable{};
  if(*count == 1)
  {
    result = make_variable({});
  }
  else
  {
    for(auto index = -*count; index < 0; ++index)
    {
      result.value.append(result.value.empty() ? "" : ", ").append(describe(index));
    }
  }
  lua_pop(&state, *count);
  return result;
}

///
///
auto debug_pause::set_variable(const int reference, const std::string_view name, const std::string_view expression)
  -> std::expected<debug_variable, std::string>
{
  if(reference < 1 || static_cast<std::size_t>(reference) > containers_.size())
  {
    return std::unexpected{std::string{"that variable is gone"}};
  }
  const auto place = containers_.at(static_cast<std::size_t>(reference) - 1);
  const auto frame = place.kind == container_kind::value ? 0 : place.level - base_;
  if(const auto evaluated = evaluate_to_stack(frame, expression, 1); !evaluated)
  {
    return std::unexpected{evaluated.error()};
  }
  if(place.kind == container_kind::value)
  {
    return assign_child(reference, name);
  }

  auto& state = *thread_;
  luaL_checkstack(&state, 4, nullptr);
  auto info = lua_Debug{};
  if(lua_getstack(&state, place.level, &info) == 0)
  {
    lua_pop(&state, 1);
    return std::unexpected{std::string{"that frame is gone"}};
  }
  auto assigned = false;
  if(place.kind == container_kind::locals)
  {
    if(const auto local = find_local(state, info, name); local != 0)
    {
      lua_pushvalue(&state, -1);
      lua_setlocal(&state, &info, local);
      assigned = true;
    }
  }
  else
  {
    lua_getinfo(&state, "f", &info);
    const auto function = lua_gettop(&state);
    if(const auto upvalue = find_upvalue(state, function, name); upvalue != 0)
    {
      lua_pushvalue(&state, -2);
      lua_setupvalue(&state, function, upvalue);
      assigned = true;
    }
    lua_pop(&state, 1);
  }
  if(!assigned)
  {
    lua_pop(&state, 1);
    return std::unexpected{std::format("there is no variable '{}' to assign", name)};
  }
  auto result = make_variable(std::string{name});
  lua_pop(&state, 1);
  return result;
}

///
///
auto debug_pause::is_true(const int frame, const std::string_view expression) -> std::expected<bool, std::string>
{
  if(const auto evaluated = evaluate_to_stack(frame, expression, 1); !evaluated)
  {
    return std::unexpected{evaluated.error()};
  }
  const auto result = lua_toboolean(thread_, -1) != 0;
  lua_pop(thread_, 1);
  return result;
}

///
///
auto debug_pause::interpolate(const int frame, const std::string_view message) -> std::string
{
  auto result = std::string{};
  auto rest = message;
  while(!rest.empty())
  {
    const auto open = rest.find('{');
    const auto close = open == std::string_view::npos ? open : rest.find('}', open);
    if(close == std::string_view::npos)
    {
      result.append(rest);
      break;
    }
    result.append(rest.substr(0, open));
    const auto expression = rest.substr(open + 1, close - open - 1);
    rest.remove_prefix(close + 1);
    if(const auto evaluated = evaluate_to_stack(frame, expression, 1); !evaluated)
    {
      result.append(std::format("{{{}}}", evaluated.error()));
      continue;
    }
    result.append(lua_type(thread_, -1) == LUA_TSTRING ? text_at(*thread_, -1) : describe(-1));
    lua_pop(thread_, 1);
  }
  return result;
}

///
///
auto debug_pause::describe(const int index) -> std::string
{
  auto& state = *thread_;
  luaL_checkstack(&state, 3, nullptr);
  const auto value = lua_absindex(&state, index);
  switch(lua_type(&state, value))
  {
  case LUA_TNIL: return "nil";
  case LUA_TBOOLEAN: return lua_toboolean(&state, value) != 0 ? "true" : "false";
  case LUA_TNUMBER: return text_at(state, value);
  case LUA_TSTRING:
  {
    auto size = std::size_t{0};
    const auto* const text = lua_tolstring(&state, value, &size);
    return lua_quoted(std::string_view{text, size});
  }
  case LUA_TFUNCTION:
  {
    auto info = lua_Debug{};
    lua_pushvalue(&state, value);
    lua_getinfo(&state, ">S", &info);
    if(std::string_view{info.what} == "C")
    {
      return "function [C]";
    }
    return std::format("function ({}:{})", static_cast<const char*>(info.short_src), info.linedefined);
  }
  case LUA_TTABLE:
  case LUA_TUSERDATA: break;
  default: return luaL_typename(&state, value);
  }

  if(luaL_getmetafield(&state, value, "__tostring") != LUA_TNIL)
  {
    lua_pop(&state, 1);
    lua_pushcfunction(&state, &guarded<&tostring_value>);
    lua_pushvalue(&state, value);
    if(const auto written = call_isolated(1, 1); written)
    {
      auto result = text_at(state, -1);
      lua_pop(&state, 1);
      return result;
    }
  }
  if(luaL_getmetafield(&state, value, "__name") == LUA_TSTRING)
  {
    auto result = text_at(state, -1);
    lua_pop(&state, 1);
    return result;
  }
  lua_settop(&state, value);
  if(lua_type(&state, value) == LUA_TUSERDATA)
  {
    return "userdata";
  }
  if(luaL_getmetafield(&state, value, "__pairs") != LUA_TNIL)
  {
    lua_pop(&state, 1);
    return "{…}";
  }
  lua_pushnil(&state);
  if(lua_next(&state, value) == 0)
  {
    return "{}";
  }
  lua_pop(&state, 2);
  return "{…}";
}

///
///
auto debug_pause::make_variable(std::string name) -> debug_variable
{
  auto& state = *thread_;
  luaL_checkstack(&state, 2, nullptr);
  auto result = debug_variable{.name = std::move(name), .value = describe(-1), .type = luaL_typename(&state, -1)};
  const auto type = lua_type(&state, -1);
  if(type == LUA_TUSERDATA)
  {
    if(const auto name = luaL_getmetafield(&state, -1, "__name"); name != LUA_TNIL)
    {
      if(name == LUA_TSTRING)
      {
        result.type = text_at(state, -1);
      }
      lua_pop(&state, 1);
    }
  }
  auto expands = type == LUA_TTABLE;
  if(type == LUA_TUSERDATA && lua_getmetatable(&state, -1) != 0)
  {
    lua_pop(&state, 1);
    expands = true;
  }
  if(expands)
  {
    lua_pushvalue(&state, -1);
    result.reference = add_container(container_kind::value, 0);
    lua_pop(&state, 1);
    if(type == LUA_TTABLE)
    {
      result.indexed = static_cast<std::size_t>(lua_rawlen(&state, -1));
    }
  }
  return result;
}

///
///
auto debug_pause::add_container(const container_kind kind, const int level) -> int
{
  auto& state = *thread_;
  luaL_checkstack(&state, 3, nullptr);
  if(values_ == LUA_NOREF)
  {
    lua_createtable(&state, 0, 0);
    values_ = luaL_ref(&state, LUA_REGISTRYINDEX);
  }
  containers_.push_back(container{.kind = kind, .level = level});
  const auto reference = static_cast<int>(containers_.size());
  lua_rawgeti(&state, LUA_REGISTRYINDEX, values_);
  lua_pushvalue(&state, -2);
  lua_rawseti(&state, -2, reference);
  lua_pop(&state, 1);
  return reference;
}

///
///
auto debug_pause::push_container_value(const int reference) -> void
{
  auto& state = *thread_;
  luaL_checkstack(&state, 2, nullptr);
  lua_rawgeti(&state, LUA_REGISTRYINDEX, values_);
  lua_rawgeti(&state, -1, reference);
  lua_remove(&state, -2);
}

///
///
auto debug_pause::call_isolated(const int arguments, const int results) -> std::expected<int, std::string>
{
  auto& state = *thread_;
  auto* const runner = lua_newthread(&state);
  context::impl_t::owner_of(state).hook_thread(*runner);
  lua_rotate(&state, -(arguments + 2), 1);
  lua_xmove(&state, runner, arguments + 1);

  clock_->deadline = std::chrono::steady_clock::now() + evaluation_limit;
  auto count = 0;
  const auto status = lua_resume(runner, &state, arguments, &count);
  clock_->deadline.reset();

  if(status != LUA_OK)
  {
    auto message = std::string{"the code yielded, which it cannot do here"};
    if(status != LUA_YIELD)
    {
      // Not described through its __tostring, which would take another
      // evaluation; an error object worth reading is a string as a rule.
      message = lua_type(runner, -1) == LUA_TSTRING ? text_at(*runner, -1)
                                                    : std::format("an error object, a {}", luaL_typename(runner, -1));
    }
    lua_pop(&state, 1);
    return std::unexpected{std::move(message)};
  }
  if(results != LUA_MULTRET)
  {
    lua_settop(runner, results);
    count = results;
  }
  luaL_checkstack(&state, count + 1, nullptr);
  lua_xmove(runner, &state, count);
  lua_rotate(&state, -(count + 1), -1);
  lua_pop(&state, 1);
  return count;
}

///
///
auto debug_pause::evaluate_to_stack(const int frame, const std::string_view expression, const int results)
  -> std::expected<int, std::string>
{
  auto& state = *thread_;
  const auto level = base_ + frame;
  auto info = lua_Debug{};
  if(frame < 0 || lua_getstack(&state, level, &info) == 0)
  {
    return std::unexpected{std::string{"there is no such frame"}};
  }
  luaL_checkstack(&state, 4, nullptr);
  const auto as_expression = std::format("return {}", expression);
  if(luaL_loadbufferx(&state, as_expression.data(), as_expression.size(), "=evaluate", "t") != LUA_OK)
  {
    lua_pop(&state, 1);
    if(luaL_loadbufferx(&state, expression.data(), expression.size(), "=evaluate", "t") != LUA_OK)
    {
      auto message = text_at(state, -1);
      lua_pop(&state, 1);
      return std::unexpected{std::move(message)};
    }
  }
  // The frame's variables, as the chunk's globals.
  lua_createtable(&state, 0, 0);
  lua_createtable(&state, 0, 2);
  lua_pushlightuserdata(&state, this);
  lua_pushinteger(&state, level);
  lua_pushcclosure(&state, &guarded<&index_frame>, 2);
  lua_setfield(&state, -2, "__index");
  lua_pushlightuserdata(&state, this);
  lua_pushinteger(&state, level);
  lua_pushcclosure(&state, &guarded<&assign_frame>, 2);
  lua_setfield(&state, -2, "__newindex");
  lua_setmetatable(&state, -2);
  lua_setupvalue(&state, -2, 1);
  return call_isolated(0, results);
}

///
///
auto debug_pause::children(
  const int reference, const variable_filter filter, const std::size_t start, const std::size_t count)
  -> std::vector<debug_variable>
{
  auto& state = *thread_;
  luaL_checkstack(&state, 4, nullptr);
  push_container_value(reference);
  const auto value = lua_gettop(&state);
  const auto sequence = lua_type(&state, value) == LUA_TTABLE ? static_cast<lua_Integer>(lua_rawlen(&state, value)) : 0;
  lua_pushcfunction(&state, &guarded<&collect_children>);
  lua_pushvalue(&state, value);
  if(!call_isolated(1, 1) || lua_type(&state, -1) != LUA_TTABLE)
  {
    lua_settop(&state, value - 1);
    return {};
  }
  const auto collected = lua_gettop(&state);

  auto entries = std::vector<child_entry>{};
  const auto total = static_cast<lua_Integer>(lua_rawlen(&state, collected));
  for(auto position = lua_Integer{1}; position < total; position += 2)
  {
    lua_rawgeti(&state, collected, position);
    auto entry = key_entry(*this, sequence);
    entry.position = position;
    lua_pop(&state, 1);
    const auto indexed = entry.rank == 0;
    if(filter == variable_filter::all || (filter == variable_filter::indexed) == indexed)
    {
      entries.push_back(std::move(entry));
    }
  }
  std::ranges::stable_sort(
    entries,
    [](const child_entry& left, const child_entry& right) -> bool
    {
      if(left.rank != right.rank)
      {
        return left.rank < right.rank;
      }
      if(left.rank < 2)
      {
        return left.number < right.number;
      }
      return left.rank == 2 && left.name < right.name;
    });

  auto result = std::vector<debug_variable>{};
  const auto first = std::min(start, entries.size());
  const auto last = count == 0 ? entries.size() : std::min(entries.size(), first + count);
  for(auto index = first; index < last; ++index)
  {
    auto& entry = entries.at(index);
    lua_rawgeti(&state, collected, entry.position + 1);
    result.push_back(make_variable(std::move(entry.name)));
    lua_pop(&state, 1);
  }
  lua_settop(&state, value - 1);
  return result;
}

///
///
auto debug_pause::assign_child(const int reference, const std::string_view name)
  -> std::expected<debug_variable, std::string>
{
  auto& state = *thread_;
  luaL_checkstack(&state, 5, nullptr);
  const auto assigned = lua_gettop(&state);
  lua_pushcfunction(&state, &guarded<&assign_field>);
  push_container_value(reference);
  if(!push_key(state, name))
  {
    lua_settop(&state, assigned - 1);
    return std::unexpected{std::format("cannot assign '{}'", name)};
  }
  lua_pushvalue(&state, assigned);
  const auto written = call_isolated(3, 1);
  if(!written)
  {
    lua_settop(&state, assigned - 1);
    return std::unexpected{written.error()};
  }
  auto result = make_variable(std::string{name});
  lua_settop(&state, assigned - 1);
  return result;
}

} // namespace arude::script::detail
