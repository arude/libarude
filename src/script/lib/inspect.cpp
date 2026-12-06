///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude.inspect, and the inspect() behind it.
///
#include "script/detail/guarded.hpp"
#include "script/lib/base_library.hpp"

#include <lauxlib.h>
#include <lua.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace arude::script::detail
{
namespace
{

// Lua's reserved words, which cannot be written as a bare key. global is new
// in Lua 5.5.
inline constexpr auto reserved_words =
  std::array<std::string_view, 23>{"and",      "break",  "do",     "else", "elseif", "end",   "false", "for",
                                   "function", "global", "goto",   "if",   "in",     "local", "nil",   "not",
                                   "or",       "repeat", "return", "then", "true",   "until", "while"};

///
/// \param text A key.
/// \return Whether it can be written bare, as name = value.
///
auto is_identifier(const std::string_view text) -> bool
{
  const auto letter = [](const char c) -> bool { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
  const auto digit = [](const char c) -> bool { return c >= '0' && c <= '9'; };
  return !text.empty() &&
         letter(text.front()) &&
         std::ranges::all_of(text, [&](const char c) -> bool { return letter(c) || digit(c); }) &&
         !std::ranges::contains(reserved_words, text);
}

///
/// \param text A string's bytes.
/// \return The string as a Lua literal, in double quotes, with control
///         characters escaped as three decimal digits.
///
auto quoted(const std::string_view text) -> std::string
{
  auto out = std::string{"\""};
  for(const auto c : text)
  {
    switch(c)
    {
    case '"': out.append("\\\""); break;
    case '\\': out.append("\\\\"); break;
    case '\n': out.append("\\n"); break;
    case '\r': out.append("\\r"); break;
    case '\t': out.append("\\t"); break;
    default:
      if(const auto byte = static_cast<unsigned char>(c); byte < 0x20 || byte == 0x7f)
      {
        out.append(std::format("\\{:03}", byte));
      }
      else
      {
        out.push_back(c);
      }
    }
  }
  out.push_back('"');
  return out;
}

///
/// A key of a table, as it is ordered: numbers first by value, then strings
/// by their bytes, then everything else by type and description.
///
struct sort_key final
{
  ///
  /// Numbers, then strings, then the rest.
  ///
  int rank = 0;

  ///
  /// The value, for numbers.
  ///
  lua_Number number = 0.0;

  ///
  /// The bytes, for strings; the type and description for the rest.
  ///
  std::string text;

  ///
  /// Where the key is in the table of keys inspect() collects.
  ///
  lua_Integer slot = 0;
};

///
/// Writes values, keeping track of the tables being written further up.
///
class inspector final
{
public:
  ///
  /// Ctor.
  /// \param state The state.
  /// \param options How to write.
  ///
  inspector(lua_State& state, const inspect_options& options);

  ///
  /// Writes the value at an index.
  /// \param index An absolute index.
  /// \param depth How many tables deep the value is.
  ///
  auto write(int index, int depth) -> void;

  ///
  /// \return What has been written.
  ///
  [[nodiscard]] auto text() -> std::string&;

private:
  ///
  /// Writes a table.
  /// \param index An absolute index.
  /// \param depth How many tables deep it is.
  ///
  auto write_table(int index, int depth) -> void;

  ///
  /// Writes a table's array part, up to its border.
  /// \param index An absolute index of the table.
  /// \param depth How many tables deep the table is.
  /// \param through_pairs Whether to read it through its metamethods.
  /// \param first Whether no entry has been written yet; updated.
  /// \return The border: how long the array part is.
  ///
  auto write_elements(int index, int depth, bool through_pairs, bool& first) -> lua_Integer;

  ///
  /// Collects a table's keys outside the array part into a table of keys,
  /// and sorts them.
  /// \param index An absolute index of the table.
  /// \param keys An absolute index of the table of keys to fill.
  /// \param length The border, below which keys are the array part's.
  /// \param through_pairs Whether to iterate through __pairs, which is then
  ///        just below the table of keys.
  /// \return The keys, in the order they are written.
  ///
  auto collect_keys(int index, int keys, lua_Integer length, bool through_pairs) -> std::vector<sort_key>;

  ///
  /// Notes the key on top of the stack, unless it is in the array part,
  /// leaving it there.
  /// \param keys An absolute index of the table of keys.
  /// \param length The border.
  /// \param order The keys so far; the new one is appended.
  ///
  auto add_key(int keys, lua_Integer length, std::vector<sort_key>& order) -> void;

  ///
  /// Writes a table's keys outside the array part, with their values.
  /// \param index An absolute index of the table.
  /// \param keys An absolute index of the table of keys.
  /// \param order The keys, in order.
  /// \param depth How many tables deep the table is.
  /// \param through_pairs Whether to read values through __index.
  /// \param first Whether no entry has been written yet; updated.
  ///
  auto write_fields(int index, int keys, const std::vector<sort_key>& order, int depth, bool through_pairs, bool& first)
    -> void;

  ///
  /// Writes one key and its value, as an entry of a table.
  /// \param key An absolute index of the key.
  /// \param value An absolute index of the value.
  /// \param depth How many tables deep the entry is.
  ///
  auto write_entry(int key, int value, int depth) -> void;

  ///
  /// Starts an entry: a separator after the first, and in block mode a new
  /// line and the indentation.
  /// \param first Whether it is the table's first entry.
  /// \param depth How many tables deep the entry is.
  ///
  auto begin_entry(bool first, int depth) -> void;

  ///
  /// Writes the value at an index as tostring() would, through __tostring or
  /// __name.
  /// \param index An absolute index.
  ///
  auto write_described(int index) -> void;

  lua_State* state_;
  inspect_options options_;
  std::string text_;
  std::vector<const void*> path_;
};

///
///
inspector::inspector(lua_State& state, const inspect_options& options)
  : state_{&state}
  , options_{options}
{
}

// Recursive over nested tables, but never deeper than inspect_options::max_depth.
// NOLINTBEGIN(misc-no-recursion)

///
///
auto inspector::write(const int index, const int depth) -> void
{
  switch(lua_type(state_, index))
  {
  case LUA_TNIL: text_.append("nil"); break;
  case LUA_TBOOLEAN: text_.append(lua_toboolean(state_, index) != 0 ? "true" : "false"); break;
  case LUA_TSTRING:
  {
    auto size = std::size_t{0};
    const auto* const bytes = lua_tolstring(state_, index, &size);
    text_.append(quoted(std::string_view{bytes, size}));
    break;
  }
  case LUA_TTABLE: write_table(index, depth); break;
  default: write_described(index); break;
  }
}

///
///
auto inspector::text() -> std::string&
{
  return text_;
}

///
///
auto inspector::write_table(const int index, const int depth) -> void
{
  const auto* const identity = lua_topointer(state_, index);
  if(std::ranges::contains(path_, identity))
  {
    text_.append("<cycle>");
    return;
  }
  if(depth >= options_.depth)
  {
    text_.append("{...}");
    return;
  }
  luaL_checkstack(state_, 8, "inspect: nesting too deep");
  path_.push_back(identity);

  // A table with __pairs, such as a read-only view, is written as pairs()
  // sees it: its length through __len, its elements through __index, and its
  // other keys through __pairs. Its raw content may well be empty.
  const auto through_pairs = luaL_getmetafield(state_, index, "__pairs") != LUA_TNIL;

  text_.push_back('{');
  auto first = true;
  const auto length = write_elements(index, depth, through_pairs, first);
  lua_createtable(state_, 0, 0);
  const auto keys = lua_gettop(state_);
  write_fields(index, keys, collect_keys(index, keys, length, through_pairs), depth, through_pairs, first);
  lua_pop(state_, through_pairs ? 2 : 1);

  if(options_.block && !first)
  {
    text_.push_back('\n');
    text_.append(static_cast<std::size_t>(depth) * 2, ' ');
  }
  text_.push_back('}');
  path_.pop_back();
}

///
///
auto inspector::write_elements(const int index, const int depth, const bool through_pairs, bool& first) -> lua_Integer
{
  const auto length = through_pairs ? luaL_len(state_, index) : static_cast<lua_Integer>(lua_rawlen(state_, index));
  for(auto position = lua_Integer{1}; position <= length; ++position)
  {
    begin_entry(first, depth + 1);
    first = false;
    if(through_pairs)
    {
      lua_geti(state_, index, position);
    }
    else
    {
      lua_rawgeti(state_, index, position);
    }
    write(lua_gettop(state_), depth + 1);
    lua_pop(state_, 1);
  }
  return length;
}

///
///
auto inspector::collect_keys(const int index, const int keys, const lua_Integer length, const bool through_pairs)
  -> std::vector<sort_key>
{
  auto order = std::vector<sort_key>{};
  if(through_pairs)
  {
    // __pairs gives an iterator, a state and a first control value; the
    // iterator is called with the other two until the key it gives is nil.
    lua_pushvalue(state_, keys - 1);
    lua_pushvalue(state_, index);
    lua_call(state_, 1, 3);
    const auto iterator = lua_gettop(state_) - 2;
    while(true)
    {
      lua_pushvalue(state_, iterator);
      lua_pushvalue(state_, iterator + 1);
      lua_pushvalue(state_, iterator + 2);
      lua_call(state_, 2, 1);
      if(lua_isnil(state_, -1))
      {
        lua_pop(state_, 1);
        break;
      }
      add_key(keys, length, order);
      lua_replace(state_, iterator + 2);
    }
    lua_pop(state_, 3);
  }
  else
  {
    lua_pushnil(state_);
    while(lua_next(state_, index) != 0)
    {
      lua_pop(state_, 1);
      add_key(keys, length, order);
    }
  }
  std::ranges::sort(
    order,
    [](const sort_key& lhs, const sort_key& rhs) -> bool
    {
      if(lhs.rank != rhs.rank)
      {
        return lhs.rank < rhs.rank;
      }
      return lhs.rank == 0 ? lhs.number < rhs.number : lhs.text < rhs.text;
    });
  return order;
}

///
///
auto inspector::add_key(const int keys, const lua_Integer length, std::vector<sort_key>& order) -> void
{
  if(lua_isinteger(state_, -1) != 0)
  {
    if(const auto position = lua_tointeger(state_, -1); position >= 1 && position <= length)
    {
      return;
    }
  }
  auto key = sort_key{.slot = static_cast<lua_Integer>(order.size()) + 1};
  auto size = std::size_t{0};
  switch(lua_type(state_, -1))
  {
  case LUA_TNUMBER: key.number = lua_tonumber(state_, -1); break;
  case LUA_TSTRING:
  {
    key.rank = 1;
    const auto* const bytes = lua_tolstring(state_, -1, &size);
    key.text.assign(bytes, size);
    break;
  }
  default:
  {
    key.rank = 2;
    const auto* const description = luaL_tolstring(state_, -1, &size);
    key.text.assign(description, size);
    lua_pop(state_, 1);
    break;
  }
  }
  lua_pushvalue(state_, -1);
  lua_rawseti(state_, keys, key.slot);
  order.push_back(std::move(key));
}

///
///
auto inspector::write_fields(
  const int index,
  const int keys,
  const std::vector<sort_key>& order,
  const int depth,
  const bool through_pairs,
  bool& first) -> void
{
  for(const auto& key : order)
  {
    begin_entry(first, depth + 1);
    first = false;
    lua_rawgeti(state_, keys, key.slot);
    lua_pushvalue(state_, -1);
    if(through_pairs)
    {
      lua_gettable(state_, index);
    }
    else
    {
      lua_rawget(state_, index);
    }
    write_entry(lua_gettop(state_) - 1, lua_gettop(state_), depth + 1);
    lua_pop(state_, 2);
  }
}

///
///
auto inspector::write_entry(const int key, const int value, const int depth) -> void
{
  if(lua_type(state_, key) == LUA_TSTRING)
  {
    auto size = std::size_t{0};
    const auto* const bytes = lua_tolstring(state_, key, &size);
    if(const auto name = std::string_view{bytes, size}; is_identifier(name))
    {
      text_.append(name);
      text_.append(" = ");
      write(value, depth);
      return;
    }
  }
  text_.push_back('[');
  write(key, depth);
  text_.append("] = ");
  write(value, depth);
}

// NOLINTEND(misc-no-recursion)

///
///
auto inspector::begin_entry(const bool first, const int depth) -> void
{
  if(options_.block)
  {
    if(!first)
    {
      text_.push_back(',');
    }
    text_.push_back('\n');
    text_.append(static_cast<std::size_t>(depth) * 2, ' ');
  }
  else if(!first)
  {
    text_.append(", ");
  }
}

///
///
auto inspector::write_described(const int index) -> void
{
  auto size = std::size_t{0};
  const auto* const description = luaL_tolstring(state_, index, &size);
  text_.append(description, size);
  lua_pop(state_, 1);
}

///
/// arude.inspect(value [, options]): options.block for one entry per line,
/// options.depth for how deep to go.
/// \param state The calling state.
/// \return 1: the text.
///
auto inspect_value(lua_State& state) -> int
{
  luaL_checkany(&state, 1);
  auto options = inspect_options{};
  if(!lua_isnoneornil(&state, 2))
  {
    luaL_checktype(&state, 2, LUA_TTABLE);
    lua_getfield(&state, 2, "block");
    options.block = lua_toboolean(&state, -1) != 0;
    lua_getfield(&state, 2, "depth");
    if(!lua_isnil(&state, -1))
    {
      options.depth = static_cast<int>(
        std::clamp(luaL_checkinteger(&state, -1), lua_Integer{0}, lua_Integer{inspect_options::max_depth}));
    }
    lua_pop(&state, 2);
  }
  const auto text = inspect(state, 1, options);
  lua_pushlstring(&state, text.data(), text.size());
  return 1;
}

} // namespace

///
///
auto register_inspect(lua_State& state) -> void
{
  lua_pushcfunction(&state, &guarded<&inspect_value>);
  lua_setfield(&state, -2, "inspect");
}

///
///
auto inspect(lua_State& state, const int index, const inspect_options& options) -> std::string
{
  auto writer = inspector{state, options};
  writer.write(lua_absindex(&state, index), 0);
  return std::move(writer.text());
}

} // namespace arude::script::detail
