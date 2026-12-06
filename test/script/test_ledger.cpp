///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// The ledger: who owns the code running, and releasing what an owner
/// registered. Scripts cannot reach the ledger, so the test binds a probe
/// into it. Checks inside Lua are made with assert().
///

#include "arude/log.hpp"
#include "arude/script/bind.hpp"
#include "arude/script/context.hpp"
#include "arude/script/detail/binding.hpp"
#include "test/helpers/log_recorder.hpp"

#include <catch2/catch_test_macros.hpp>
#include <lua.h>

#include <chrono>
#include <string>
#include <tuple>

namespace
{

///
/// Sets the owner, as the addon manager does around its calls into an addon.
/// Only for the main thread, as are the probe's other functions.
/// \param state The context's state.
/// \param id The addon, or empty for none.
///
auto become(lua_State& state, const std::string& id) -> void
{
  arude::script::detail::push_internal_table(state);
  lua_getfield(&state, -1, "owner_box");
  if(id.empty())
  {
    lua_pushnil(&state);
  }
  else
  {
    lua_pushlstring(&state, id.data(), id.size());
  }
  lua_rawseti(&state, -2, 1);
  lua_pop(&state, 2);
}

///
/// \param state The context's state.
/// \return The owner, or empty for none.
///
auto owner(lua_State& state) -> std::string
{
  arude::script::detail::push_internal_table(state);
  lua_getfield(&state, -1, "owner_box");
  lua_rawgeti(&state, -1, 1);
  auto id = std::string{lua_isstring(&state, -1) != 0 ? lua_tostring(&state, -1) : ""};
  lua_pop(&state, 3);
  return id;
}

///
/// Calls ledger[name](id).
/// \param state The context's state.
/// \param name release or count.
/// \param id The addon.
/// \return What it returns, as an integer; 0 for nothing.
///
auto call_ledger(lua_State& state, const char* const name, const std::string& id) -> int
{
  arude::script::detail::push_internal_table(state);
  lua_getfield(&state, -1, "ledger");
  lua_getfield(&state, -1, name);
  lua_pushlstring(&state, id.data(), id.size());
  lua_call(&state, 1, 1);
  const auto result = static_cast<int>(lua_tointeger(&state, -1));
  lua_pop(&state, 3);
  return result;
}

///
/// Binds the probe as module probe.
/// \param lua The context.
///
auto bind_probe(arude::script::context& lua) -> void
{
  arude::script::module(lua, "probe")
    .function("become", [&lua](const std::string& id) -> void { become(lua.state(), id); })
    .function("owner", [&lua] -> std::string { return owner(lua.state()); })
    .function(
      "release", [&lua](const std::string& id) -> void { std::ignore = call_ledger(lua.state(), "release", id); })
    .function("count", [&lua](const std::string& id) -> int { return call_ledger(lua.state(), "count", id); });
}

} // namespace

SCENARIO("Releasing an owner undoes what it registered, and nothing else", "[script][ledger]")
{
  GIVEN("a signal, a function to hook, and things registered by alpha and by the host")
  {
    auto lua = arude::script::context::create();
    bind_probe(lua);
    lua.run(
      "changed = arude.signals.new('changed') "
      "heard = {} "
      "player = { play = function() return 'played' end } "
      "original_play = player.play "
      "probe.become('alpha') "
      "changed:connect(function(value) heard[#heard + 1] = 'alpha ' .. value end) "
      "arude.hooks.wrap(player, 'play', function() return 'wrapped' end) "
      "alpha_timer = arude.timer.every(1, function() end) "
      "alpha_task = arude.tasks.spawn(function() arude.tasks.wait(10) end) "
      "probe.become('') "
      "changed:connect(function(value) heard[#heard + 1] = 'host ' .. value end) "
      "host_timer = arude.timer.every(1, function() end)",
      "registering");

    THEN("the ledger holds what alpha registered, and not what the host did")
    {
      REQUIRE(lua.evaluate("probe.count('alpha')") == "4");
      REQUIRE(lua.evaluate("probe.count('')") == "0");
    }

    WHEN("alpha is released")
    {
      lua.run("probe.release('alpha')", "releasing");

      THEN("its connection, hook, timer and task are gone, and the host's are not")
      {
        REQUIRE_NOTHROW(lua.run(
          "changed:emit(1);"
          "assert(#heard == 1 and heard[1] == 'host 1');"
          "assert(player.play == original_play);"
          "assert(not alpha_timer.active and host_timer.active);"
          "assert(alpha_task.status == 'cancelled');"
          "assert(probe.count('alpha') == 0)",
          "released"));
      }

      THEN("releasing it again does nothing")
      {
        REQUIRE_NOTHROW(lua.run("probe.release('alpha')", "again"));
      }
    }
  }
}

SCENARIO("What ends by itself leaves the ledger", "[script][ledger]")
{
  GIVEN("things alpha registered that end on their own")
  {
    const auto records = test_helpers::log_recorder{};
    auto lua = arude::script::context::create();
    bind_probe(lua);
    {
      const auto session = arude::log_session::start(test_helpers::callback_log_config());
      lua.run(
        "changed = arude.signals.new('changed') "
        "player = { play = function() end } "
        "probe.become('alpha') "
        "changed:once(function() end) "
        "connection = changed:connect(function() end) "
        "hook = arude.hooks.pre(player, 'play', function() end) "
        "later = arude.timer.after(1, function() end) "
        "every = arude.timer.every(1, function() end) "
        "task = arude.tasks.spawn(function() arude.tasks.wait(1) end) "
        "quick = arude.tasks.spawn(function() end) "
        "failing = arude.tasks.spawn(function() error('on purpose') end) "
        "assert(probe.count('alpha') == 6)",
        "registering");
    }

    THEN("each leaves it as it ends, a task that failed too")
    {
      REQUIRE(records.on("lua").size() == 1);
      REQUIRE_NOTHROW(lua.run(
        "changed:emit() connection:disconnect() hook:remove() every:cancel();"
        "assert(probe.count('alpha') == 2)",
        "ending"));
      std::ignore = lua.run_due(std::chrono::steady_clock::now() + std::chrono::seconds{2});
      REQUIRE(lua.evaluate("probe.count('alpha')") == "0");
    }
  }
}

SCENARIO("Code runs as the owner of what it was registered by", "[script][ledger]")
{
  GIVEN("callbacks registered by alpha that note who they run as")
  {
    auto lua = arude::script::context::create();
    bind_probe(lua);
    lua.run(
      "seen = {} "
      "local function note(what) seen[#seen + 1] = what .. ' ' .. probe.owner() end "
      "changed = arude.signals.new('changed') "
      "player = { play = function() note('play') end } "
      "probe.become('alpha') "
      "changed:connect(function() note('callback') end) "
      "arude.hooks.pre(player, 'play', function() note('pre') end) "
      "arude.hooks.wrap(player, 'play', function(super) note('wrap') super() end) "
      "arude.timer.after(1, function() note('timer') end) "
      "arude.tasks.spawn(function() arude.tasks.wait(1) changed:connect(function() end) end) "
      "probe.become('beta')",
      "registering");

    THEN("the owner is cleared once the outermost call returns")
    {
      REQUIRE(lua.evaluate("probe.owner()") == "\"\"");
    }

    THEN("callbacks and pre-hooks run as alpha, a wrapper as its caller, and the owner is put back")
    {
      REQUIRE_NOTHROW(lua.run(
        "probe.become('beta') changed:emit() player.play();"
        "assert(table.concat(seen, ',') == 'callback alpha,pre alpha,wrap beta,play beta', table.concat(seen, ','));"
        "assert(probe.owner() == 'beta')",
        "calling"));
    }

    THEN("timers and tasks run as alpha, so what a task registers is alpha's")
    {
      REQUIRE(lua.evaluate("probe.count('alpha')") == "5");
      std::ignore = lua.run_due(std::chrono::steady_clock::now() + std::chrono::seconds{2});
      REQUIRE(lua.evaluate("seen[1]") == "\"timer alpha\"");
      // The timer and the task are done, and the task connected a callback.
      REQUIRE(lua.evaluate("probe.count('alpha')") == "4");
    }
  }
}
