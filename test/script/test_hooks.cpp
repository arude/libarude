///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude.hooks: pre- and post-hooks and wrappers on scripts' functions.
/// Checks inside Lua are made with assert().
///

#include "arude/log.hpp"
#include "arude/script/context.hpp"
#include "arude/script/generate_stubs.hpp"
#include "test/helpers/log_recorder.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

SCENARIO("Hooks run around a script's function", "[script][hooks]")
{
  GIVEN("a table with a function that records its calls")
  {
    auto lua = arude::script::context::create();
    lua.run(
      "calls = {} "
      "player = { volume = 5 } "
      "function player.set_volume(value) calls[#calls + 1] = 'set ' .. value player.volume = value return value, 'ok' "
      "end",
      "player");

    THEN("pre-hooks run before it and post-hooks after, with its arguments, and its results are kept")
    {
      REQUIRE_NOTHROW(lua.run(
        "arude.hooks.pre(player, 'set_volume', function(value) calls[#calls + 1] = 'pre ' .. value end);"
        "arude.hooks.post(player, 'set_volume', function(value) calls[#calls + 1] = 'post ' .. value end);"
        "local a, b = player.set_volume(7);"
        "assert(a == 7 and b == 'ok');"
        "assert(table.concat(calls, ',') == 'pre 7,set 7,post 7')",
        "hooked"));
    }

    THEN("wrappers decide the result, the last added called first, each given the next as super")
    {
      REQUIRE_NOTHROW(lua.run(
        "arude.hooks.wrap(player, 'set_volume', function(super, value) return super(value * 2) end);"
        "arude.hooks.wrap(player, 'set_volume', function(super, value)"
        "  if value > 10 then return nil, 'too loud' end return super(value + 1) end);"
        "assert(select(2, player.set_volume(20)) == 'too loud');"
        "assert(player.set_volume(2) == 6 and player.volume == 6)",
        "wrapped"));
    }

    THEN("removing the last hook puts the function back, and removing twice does nothing")
    {
      REQUIRE_NOTHROW(lua.run(
        "local original = player.set_volume;"
        "local first = arude.hooks.pre(player, 'set_volume', function() end);"
        "local second = arude.hooks.wrap(player, 'set_volume', function(super, ...) return super(...) end);"
        "assert(player.set_volume ~= original and first.active);"
        "first:remove() first:remove();"
        "assert(not first.active and second.active and player.set_volume ~= original);"
        "second:remove();"
        "assert(player.set_volume == original)",
        "removed"));
    }

    THEN("a hook removed during a call still runs in that call, and not in the next")
    {
      REQUIRE_NOTHROW(lua.run(
        "local count = 0 local later;"
        "arude.hooks.pre(player, 'set_volume', function() later:remove() end);"
        "later = arude.hooks.pre(player, 'set_volume', function() count = count + 1 end);"
        "player.set_volume(1) player.set_volume(2);"
        "assert(count == 1)",
        "removing"));
    }

    THEN("a function put in place of a hooked one gets a chain of its own")
    {
      REQUIRE_NOTHROW(lua.run(
        "local old = arude.hooks.pre(player, 'set_volume', function() calls[#calls + 1] = 'old' end);"
        "player.set_volume = function() calls[#calls + 1] = 'replaced' end;"
        "local new = arude.hooks.pre(player, 'set_volume', function() calls[#calls + 1] = 'new' end);"
        "player.set_volume(1);"
        "assert(table.concat(calls, ',') == 'new,replaced');"
        "old:remove() new:remove();"
        "player.set_volume(1);"
        "assert(table.concat(calls, ',') == 'new,replaced,replaced')",
        "replaced"));
    }

    THEN("an error in the function or a wrapper reaches the caller")
    {
      REQUIRE_NOTHROW(lua.run(
        "arude.hooks.wrap(player, 'set_volume', function() error('wrapper boom') end);"
        "local ok, err = pcall(player.set_volume, 1);"
        "assert(not ok and err:find('wrapper boom'))",
        "throwing"));
    }
  }
}

SCENARIO("A failing pre- or post-hook is reported, and the call goes on", "[script][hooks]")
{
  GIVEN("a function with failing hooks")
  {
    const auto records = test_helpers::log_recorder{};
    auto lua = arude::script::context::create();
    {
      const auto session = arude::log_session::start(test_helpers::callback_log_config());
      lua.run(
        "t = { f = function() return 'result' end };"
        "arude.hooks.pre(t, 'f', function() error('pre boom') end);"
        "arude.hooks.post(t, 'f', function() error('post boom') end);"
        "result = t.f()",
        "failing");
    }

    THEN("the call returned its result, and each failure was logged")
    {
      REQUIRE(lua.evaluate("result") == "\"result\"");
      const auto failures = records.on("lua");
      REQUIRE(failures.size() == 2);
      REQUIRE(failures[0].message.starts_with("A hook on f failed: failing:1: pre boom"));
      REQUIRE(failures[1].message.starts_with("A hook on f failed: failing:1: post boom"));
    }
  }
}

SCENARIO("Hooks are refused what they cannot do", "[script][hooks]")
{
  GIVEN("a context")
  {
    auto lua = arude::script::context::create();

    THEN("misuse raises errors that say so, at the script's line")
    {
      REQUIRE_NOTHROW(lua.run(
        "local function refused(pattern, fn, ...)"
        "  local ok, err = pcall(fn, ...)"
        "  assert(not ok and err:find(pattern, 1, true), err)"
        "end;"
        "refused('takes a table', arude.hooks.pre, 5, 'f', print);"
        "refused('as a string', arude.hooks.post, {}, 5, print);"
        "refused('read-only table', arude.hooks.wrap, arude.tasks, 'spawn', print);"
        "refused('read-only table', arude.hooks.pre, string, 'upper', print);"
        "refused('needs a function', arude.hooks.pre, { f = 5 }, 'f', print);"
        "refused('needs a function', arude.hooks.pre, {}, 'missing', print);"
        "refused('as the hook', arude.hooks.pre, { f = print }, 'f', 5);"
        "refused(\"call methods with ':'\", arude.hooks.pre({ f = print }, 'f', print).remove, {});"
        "local ok, err = pcall(function() arude.hooks.pre(5) end) assert(err:find('^misuse:1:'), err);"
        "local hook = arude.hooks.pre({ f = print }, 'f', print);"
        "ok, err = pcall(function() hook.active = false end) assert(err:find('cannot change'))",
        "misuse"));
    }

    THEN("the stubs declare the functions and the hook they return")
    {
      const auto stubs = arude::script::generate_stubs(lua.bindings());
      REQUIRE(stubs.contains(
        "---@param fn fun(super:function,...):any\n---@return arude.hook\nfunction arude.hooks.wrap(target, name, fn) "
        "end\n"));
      REQUIRE(stubs.contains("---@class arude.hook\n"));
    }
  }
}
