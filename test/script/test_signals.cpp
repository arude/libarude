///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude.signals: the signals scripts create, and what every signal offers
/// them. Checks inside Lua are made with assert().
///

#include "arude/log.hpp"
#include "arude/script/context.hpp"
#include "test/helpers/log_recorder.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

SCENARIO("Scripts create signals and connect callbacks to them", "[script][signals]")
{
  GIVEN("a context")
  {
    auto lua = arude::script::context::create();

    THEN("callbacks run on emit, in the order they were connected, with its arguments")
    {
      REQUIRE_NOTHROW(lua.run(
        "local sig = arude.signals.new('changed') local seen = {};"
        "sig:connect(function(a, b) seen[#seen + 1] = 'first ' .. a .. b end);"
        "sig:connect(function(a, b) seen[#seen + 1] = 'second ' .. a .. b end);"
        "sig:emit(1, 2);"
        "assert(#seen == 2 and seen[1] == 'first 12' and seen[2] == 'second 12')",
        "order"));
    }

    THEN("a disconnected callback is not called again, and once runs one time only")
    {
      REQUIRE_NOTHROW(lua.run(
        "local sig = arude.signals.new() local count, once = 0, 0;"
        "local conn = sig:connect(function() count = count + 1 end);"
        "local single = sig:once(function() once = once + 1 end);"
        "assert(conn.connected and single.connected);"
        "sig:emit() conn:disconnect() conn:disconnect() sig:emit();"
        "assert(count == 1 and once == 1 and not conn.connected and not single.connected)",
        "disconnect"));
    }

    THEN("a callback connected during an emission is first called by the next one")
    {
      REQUIRE_NOTHROW(lua.run(
        "local sig = arude.signals.new() local late = 0;"
        "sig:once(function() sig:connect(function() late = late + 1 end) end);"
        "sig:emit() assert(late == 0) sig:emit() assert(late == 1)",
        "late"));
    }

    THEN("connecting and disconnecting over and over does not keep the old callbacks")
    {
      REQUIRE_NOTHROW(lua.run(
        "local sig = arude.signals.new() for i = 1, 1000 do sig:connect(function() end):disconnect() end;"
        "local calls = 0 sig:connect(function() calls = calls + 1 end) sig:emit() assert(calls == 1)",
        "churn"));
    }

    THEN("signals and connections cannot be changed, and misuse is refused with a message")
    {
      REQUIRE_NOTHROW(lua.run(
        "local sig = arude.signals.new('s') local conn = sig:connect(function() end);"
        "assert(not pcall(function() sig.connect = nil end));"
        "assert(not pcall(function() conn.connected = false end));"
        "assert(not pcall(rawset, sig, 'x', 1));"
        "assert(getmetatable(sig) == false and tostring(sig) == 'signal s');"
        "local ok, err = pcall(sig.connect, sig, 5) assert(not ok and err:find('must be a function'));"
        "ok, err = pcall(sig.connect, {}, print) assert(not ok and err:find('not a signal'));"
        "ok, err = pcall(conn.disconnect, {}) assert(not ok and err:find('not a connection'))",
        "misuse"));
    }
  }
}

SCENARIO("A callback that fails is reported, and the others still run", "[script][signals]")
{
  GIVEN("a script signal with a failing callback between two good ones")
  {
    const auto records = test_helpers::log_recorder{};
    auto lua = arude::script::context::create();
    {
      const auto session = arude::log_session::start(test_helpers::callback_log_config());
      lua.run(
        "calls = 0 local sig = arude.signals.new('demo.changed');"
        "sig:connect(function() calls = calls + 1 end);"
        "sig:connect(function() error('boom') end);"
        "sig:connect(function() calls = calls + 1 end);"
        "sig:emit()",
        "isolation");
    }

    THEN("both good callbacks ran")
    {
      REQUIRE(lua.evaluate("calls") == "2");
    }

    THEN("the failure is logged on lua, naming the signal, with the error and its traceback")
    {
      const auto failures = records.on("lua");
      REQUIRE(failures.size() == 1);
      REQUIRE(failures[0].level == arude::log_level::error);
      REQUIRE(failures[0].message.starts_with("A callback of demo.changed failed: isolation:1: boom"));
      REQUIRE(failures[0].message.contains("stack traceback"));
    }
  }
}
