///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The prelude and the parts of the base library written in Lua: what
/// scripts share being read-only, arude.table and arude.string.
///

#include "arude/script/context.hpp"

#include <catch2/catch_test_macros.hpp>

SCENARIO("Everything scripts share is read-only", "[script][prelude]")
{
  GIVEN("a context")
  {
    auto lua = arude::script::context::create();

    THEN("arude, the libraries and the globals refuse every write")
    {
      REQUIRE_NOTHROW(lua.run(
        "assert(not pcall(function() arude.extra = 1 end));"
        "assert(not pcall(function() arude.log.info = nil end));"
        "assert(not pcall(function() arude.info.name = 'other' end));"
        "assert(not pcall(function() string.upper = nil end));"
        "assert(not pcall(function() table.insert = nil end));"
        "assert(not pcall(function() _G.print = nil end));"
        "assert(not pcall(function() _G.anything = 1 end));"
        "assert(not pcall(rawset, arude, 'extra', 1));"
        "assert(not pcall(rawset, _G, 'anything', 1));"
        "assert(rawget(arude, 'log') == nil and arude.log ~= nil)",
        "writes"));
    }

    THEN("their metatables, and the strings' one, are out of reach")
    {
      REQUIRE_NOTHROW(lua.run(
        "assert(getmetatable(arude) == 'read-only'); assert(getmetatable('') == false);"
        "assert(getmetatable(_ENV) == false); assert(not pcall(setmetatable, arude, {}));"
        "assert(('abc'):upper() == 'ABC')",
        "metatables"));
    }

    THEN("they can still be read and iterated")
    {
      REQUIRE_NOTHROW(lua.run(
        "local seen = {} for key in pairs(arude) do seen[key] = true end;"
        "assert(seen.log and seen.inspect and seen.table and seen.string);"
        "local inner = 0 for _, value in pairs(arude) do if type(value) == 'table' then inner = inner + 1;"
        "  assert(not pcall(function() value.extra = 1 end)) end end; assert(inner >= 5);"
        "assert(_G._G == _G); assert(#arude.string.split('a,b', ',') == 2)",
        "reads"));
    }

    THEN("a script's own globals stay its own, and may shadow shared ones")
    {
      REQUIRE_NOTHROW(
        lua.run("counter = 1 counter = counter + 1 print = 5 assert(counter == 2 and print == 5)", "own"));
    }

    THEN("inspect sees through the read-only views")
    {
      REQUIRE(lua.evaluate("arude.info.lua_version").starts_with("\"Lua 5.5"));
      REQUIRE(lua.evaluate("arude.table.readonly({1, 2, x = 3})") == "{1, 2, x = 3}");
      REQUIRE(lua.evaluate("arude.time").starts_with("{now = function: "));
      REQUIRE(lua.evaluate("_G").contains("_G = <cycle>"));
    }
  }
}

SCENARIO("arude.table copies, compares, merges and protects tables", "[script][prelude]")
{
  GIVEN("a context")
  {
    auto lua = arude::script::context::create();

    THEN("deep_copy copies every level, keeping shared and cyclic tables so")
    {
      REQUIRE_NOTHROW(lua.run(
        "local shared = {1} local original = {a = shared, b = shared, n = 5} original.self = original;"
        "local meta = {__index = function() return 'meta' end} setmetatable(original, meta);"
        "local copy = arude.table.deep_copy(original);"
        "assert(copy ~= original and copy.a ~= shared and copy.a == copy.b and copy.self == copy);"
        "assert(copy.n == 5 and copy.missing == 'meta' and getmetatable(copy) == meta);"
        "assert(arude.table.deep_copy(7) == 7);"
        "local view = arude.table.deep_copy(arude.info) view.name = 'changed' assert(view.name == 'changed')",
        "deep_copy"));
    }

    THEN("deep_compare lists the differences, in order")
    {
      REQUIRE_NOTHROW(lua.run(
        "local same = arude.table.deep_compare({a = {1, 2}}, {a = {1, 2}}) assert(#same == 0);"
        "local found = arude.table.deep_compare({a = 1, b = {c = 2}, gone = true}, {a = 2, b = {c = 2}, new = 1});"
        "assert(#found == 3);"
        "assert(found[1] == '.a: 1 ~= 2'); assert(found[2] == '.gone: missing on the right');"
        "assert(found[3] == '.new: missing on the left');"
        "assert(arude.table.deep_compare(1, 'x')[1] == ': 1 ~= x')",
        "deep_compare"));
    }

    THEN("merge, keys and values")
    {
      REQUIRE_NOTHROW(lua.run(
        "local merged = arude.table.merge({a = 1, b = 2}, {b = 3, c = 4});"
        "assert(merged.a == 1 and merged.b == 3 and merged.c == 4);"
        "local keys = arude.table.keys({z = 1, a = 2, [2] = 3, [1] = 4, [true] = 5});"
        "assert(keys[1] == 1 and keys[2] == 2 and keys[3] == 'a' and keys[4] == 'z' and keys[5] == true);"
        "local values = arude.table.values({b = 2, a = 1}) assert(values[1] == 1 and values[2] == 2)",
        "merge"));
    }

    THEN("lock allows changing what is there and refuses anything new")
    {
      REQUIRE_NOTHROW(lua.run(
        "local backing = {volume = 1, 10, 20} local locked = arude.table.lock(backing);"
        "locked.volume = 2 assert(backing.volume == 2);"
        "local ok, err = pcall(function() locked.volum = 3 end) assert(not ok and err:find('volum'));"
        "assert(not pcall(rawset, locked, 'other', 1));"
        "assert(#locked == 2); local n = 0 for _ in pairs(locked) do n = n + 1 end assert(n == 3);"
        "assert(getmetatable(locked) == 'locked')",
        "lock"));
    }

    THEN("readonly refuses every change, rawset included")
    {
      REQUIRE_NOTHROW(lua.run(
        "local view = arude.table.readonly({1, 2, 3, name = 'x'});"
        "local ok, err = pcall(function() view.name = 'y' end) assert(not ok and err:find('read%-only'));"
        "assert(not pcall(rawset, view, 'name', 'y'));"
        "assert(#view == 3 and view.name == 'x'); local sum = 0 for _, v in ipairs(view) do sum = sum + v end;"
        "assert(sum == 6)",
        "readonly"));
    }
  }
}

SCENARIO("arude.string fills the gaps in Lua's string library", "[script][prelude]")
{
  GIVEN("a context")
  {
    auto lua = arude::script::context::create();

    THEN("split cuts at a plain separator and keeps empty fields")
    {
      REQUIRE_NOTHROW(lua.run(
        "local parts = arude.string.split('a,,b', ',') assert(#parts == 3 and parts[2] == '');"
        "local dots = arude.string.split('1.2.3', '.') assert(#dots == 3 and dots[3] == '3');"
        "local whole = arude.string.split('abc', ';') assert(#whole == 1 and whole[1] == 'abc');"
        "local multi = arude.string.split('a--b', '--') assert(multi[2] == 'b');"
        "assert(not pcall(arude.string.split, 'abc', ''))",
        "split"));
    }

    THEN("join, trim, starts_with and ends_with")
    {
      REQUIRE_NOTHROW(lua.run(
        "assert(arude.string.join({1, 'a', true}, ', ') == '1, a, true'); assert(arude.string.join({'x', 'y'}) == "
        "'xy');"
        "assert(arude.string.trim('  padded \\t\\n') == 'padded'); assert(arude.string.trim('') == '');"
        "assert(arude.string.starts_with('prefix-rest', 'prefix')); assert(not arude.string.starts_with('a', 'ab'));"
        "assert(arude.string.ends_with('file.lua', '.lua')); assert(arude.string.ends_with('x', ''));"
        "assert(not arude.string.ends_with('a', 'ba'))",
        "string"));
    }
  }
}
