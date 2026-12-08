///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The base library every context gets as the global arude, and
/// context::evaluate(), which writes results the way arude.inspect does.
///

#include "arude/exception.hpp"
#include "arude/log.hpp"
#include "arude/script/context.hpp"
#include "arude/script/context_options.hpp"
#include "arude/script/registry.hpp"
#include "arude/script/script_error.hpp"
#include "src/script/detail/guarded.hpp"
#include "src/script/lib/base_library.hpp"
#include "test/helpers/log_recorder.hpp"

#include <catch2/catch_test_macros.hpp>
#include <lauxlib.h>
#include <lua.h>

#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace
{

///
/// Runs a chunk under a log session at a level, and returns what was logged.
/// \param code The chunk, named "test".
/// \param level The lowest level logged.
/// \return The recorder holding every record.
///
auto logged(const std::string_view code, const arude::log_level level = arude::log_level::debug)
  -> std::unique_ptr<test_helpers::log_recorder>
{
  auto records = std::make_unique<test_helpers::log_recorder>();
  auto lua = arude::script::context::create();
  {
    const auto session = arude::log_session::start(test_helpers::callback_log_config(level));
    lua.run(code, "test");
  }
  return records;
}

///
/// Throws an arude::exception, for guarded() to report.
/// \return Never returns.
///
// NOLINTNEXTLINE(misc-const-correctness): the signature guarded() takes.
auto throw_arude([[maybe_unused]] lua_State& state) -> int
{
  throw arude::exception{"arude exception from C++"};
}

///
/// Throws a std::exception, for guarded() to report.
/// \return Never returns.
///
// NOLINTNEXTLINE(misc-const-correctness): the signature guarded() takes.
auto throw_std([[maybe_unused]] lua_State& state) -> int
{
  throw std::runtime_error{"std exception from C++"};
}

///
/// Calls a C function in protected mode on a bare state.
/// \param function The function.
/// \return The error it raised.
///
auto error_of_call(const lua_CFunction function) -> std::string
{
  auto* const state = luaL_newstate();
  lua_pushcfunction(state, function);
  REQUIRE(lua_pcall(state, 0, 0, 0) == LUA_ERRRUN);
  auto message = std::string{lua_tostring(state, -1)};
  lua_close(state);
  return message;
}

} // namespace

SCENARIO("evaluate() writes what a chunk returns", "[script][base]")
{
  GIVEN("a context")
  {
    auto lua = arude::script::context::create();

    THEN("an expression gives its value, and several give a list")
    {
      REQUIRE(lua.evaluate("1 + 1") == "2");
      REQUIRE(lua.evaluate("1, nil, true, 'text'") == "1, nil, true, \"text\"");
      REQUIRE(lua.evaluate("0.5") == "0.5");
    }

    THEN("statements give nothing, or what they return")
    {
      REQUIRE(lua.evaluate("x = 3").empty());
      REQUIRE(lua.evaluate("local y = x * 2 return y") == "6");
    }

    THEN("errors are reported as by run()")
    {
      REQUIRE_THROWS_AS(lua.evaluate("this is not lua"), arude::script::exception_t);
      try
      {
        std::ignore = lua.evaluate("error('broken')");
        FAIL("no error");
      }
      catch(const arude::script::exception_t& ex)
      {
        REQUIRE(ex.data() == arude::script::script_error::runtime);
      }
    }
  }
}

SCENARIO("arude.inspect writes values readably", "[script][base]")
{
  GIVEN("a context")
  {
    auto lua = arude::script::context::create();

    THEN("tables list their array part first, then the other keys sorted")
    {
      REQUIRE(
        lua.evaluate("{1, 2, 3, x = 1, ['a b'] = 2, [10] = 3, [1.5] = 4, ['end'] = 5}") ==
        R"({1, 2, 3, [1.5] = 4, [10] = 3, ["a b"] = 2, ["end"] = 5, x = 1})");
      REQUIRE(lua.evaluate("{}") == "{}");
      REQUIRE(lua.evaluate("{[true] = 1}") == "{[true] = 1}");
      REQUIRE(lua.evaluate("{[{}] = 1}") == "{[{}] = 1}");
      REQUIRE(lua.evaluate("{['global'] = 1}") == R"({["global"] = 1})");
    }

    THEN("a table being written further up is a cycle; one met twice is written twice")
    {
      REQUIRE(lua.evaluate("local t = {} t.self = t return t") == "{self = <cycle>}");
      REQUIRE(lua.evaluate("local s = {1} return {a = s, b = s}") == "{a = {1}, b = {1}}");
    }

    THEN("strings are quoted, with control characters escaped")
    {
      REQUIRE(lua.evaluate(R"('a"b\\c\n\r\t' .. string.char(0, 127) .. 'é')") == R"("a\"b\\c\n\r\t\000\127é")");
    }

    THEN("other values are written as tostring() writes them")
    {
      REQUIRE(lua.evaluate("print").starts_with("function: "));
      REQUIRE(lua.evaluate("setmetatable({}, {__tostring = function() return 'own' end}), coroutine.create(print)")
                .starts_with("{}, thread: "));
    }

    THEN("block mode writes one entry per line, indented")
    {
      REQUIRE_NOTHROW(lua.run(
        R"(assert(arude.inspect({1, a = {2}}, {block = true}) == '{\n  1,\n  a = {\n    2\n  }\n}');)"
        R"(assert(arude.inspect({}, {block = true}) == '{}'))",
        "block"));
    }

    THEN("depth limits how far nested tables are written, within bounds")
    {
      REQUIRE_NOTHROW(lua.run(
        "assert(arude.inspect({a = {b = {}}}, {depth = 1}) == '{a = {...}}');"
        "assert(arude.inspect({}, {depth = -5}) == '{...}');"
        "local deep = {} local t = deep for i = 1, 150 do t.n = {} t = t.n end;"
        "local _, levels = arude.inspect(deep, {depth = 1000}):gsub('n = ', '');"
        "assert(levels == 100)",
        "depth"));
    }

    THEN("it insists on a value and on table options")
    {
      REQUIRE_NOTHROW(lua.run(
        "assert(not pcall(arude.inspect)); assert(not pcall(arude.inspect, 1, 'block'));"
        "assert(not pcall(arude.inspect, 1, {depth = 'deep'}))",
        "arguments"));
    }
  }
}

SCENARIO("arude.log writes records on the channel a script names", "[script][base][log]")
{
  GIVEN("chunks logging at every level")
  {
    const auto records = logged(
      "arude.log.debug('chan', 'd') arude.log.info('chan', 'i') arude.log.warn('chan', '%d items', 3)\n"
      "arude.log.error('chan', {}) arude.log.critical('chan', 'c')");

    THEN("each arrives at its level, formatted, with where it came from")
    {
      const auto chan = records->on("chan");
      REQUIRE(chan.size() == 5);
      REQUIRE(chan.at(0).level == arude::log_level::debug);
      REQUIRE(chan.at(0).message == "d (test:1)");
      REQUIRE(chan.at(1).level == arude::log_level::info);
      REQUIRE(chan.at(2).message == "3 items (test:1)");
      REQUIRE(chan.at(3).level == arude::log_level::error);
      REQUIRE(chan.at(3).message.starts_with("table: "));
      REQUIRE(chan.at(4).level == arude::log_level::critical);
      REQUIRE(chan.at(4).message == "c (test:2)");
    }
  }

  GIVEN("a log call made from C, through pcall")
  {
    const auto records = logged("pcall(arude.log.info, 'chan', 'from C')");

    THEN("the Lua line that called pcall is named")
    {
      const auto chan = records->on("chan");
      REQUIRE(chan.size() == 1);
      REQUIRE(chan.at(0).message == "from C (test:1)");
    }
  }

  GIVEN("print() with several values")
  {
    const auto records = logged("print(1, 'a', nil)");

    THEN("they arrive on the lua channel at info, separated by tabs")
    {
      const auto lua = records->on("lua");
      REQUIRE(lua.size() == 1);
      REQUIRE(lua.at(0).level == arude::log_level::info);
      REQUIRE(lua.at(0).message == "1\ta\tnil (test:1)");
    }
  }

  GIVEN("a message longer than a script may log")
  {
    const auto records = logged("arude.log.info('chan', string.rep('x', 20000))");

    THEN("it is cut off, and says so")
    {
      const auto chan = records->on("chan");
      REQUIRE(chan.size() == 1);
      REQUIRE(chan.at(0).message == std::string(std::size_t{16} * 1024, 'x') + " [truncated] (test:1)");
    }
  }

  GIVEN("a session that logs warnings and above")
  {
    const auto records = logged(
      "arude.log.info('chan', '%d', 'would not format') print('skipped too')\n"
      "assert(not arude.log.enabled('info')) assert(arude.log.enabled('warn')) assert(arude.log.enabled('critical'))\n"
      "assert(not pcall(arude.log.enabled, 'off')) assert(not pcall(arude.log.enabled, 'loud'))\n"
      "arude.log.warn('chan', 'kept')",
      arude::log_level::warn);

    THEN("only what passes the level is logged")
    {
      const auto chan = records->on("chan");
      REQUIRE(chan.size() == 1);
      REQUIRE(chan.at(0).message == "kept (test:4)");
      REQUIRE(records->on("lua").empty());
    }
  }

  GIVEN("a context")
  {
    auto lua = arude::script::context::create();

    THEN("a channel and a message are required, and a bad format is an error")
    {
      REQUIRE_NOTHROW(lua.run(
        "assert(not pcall(arude.log.info)); assert(not pcall(arude.log.info, 'chan'));"
        "assert(not pcall(arude.log.info, {}, 'm')); assert(not pcall(arude.log.info, 'chan', '%d', 'x'))",
        "arguments"));
    }
  }
}

SCENARIO("arude.info, arude.time, arude.traceback and arude.enum", "[script][base]")
{
  GIVEN("a context told about its application")
  {
    auto options = arude::script::context_options{};
    options.application = arude::script::application_info{.name = "amps", .version = "1.2.3", .api_level = 4};
    auto lua = arude::script::context::create(std::move(options));

    THEN("arude.info reports the application, Lua and the platform")
    {
      REQUIRE(lua.evaluate("arude.info.name, arude.info.version, arude.info.api_level") == R"("amps", "1.2.3", 4)");
      REQUIRE(lua.evaluate("arude.info.lua_version").starts_with("\"Lua 5.5"));
      REQUIRE_NOTHROW(lua.run(
        "local known = {linux = true, windows = true, macos = true, android = true, unknown = true};"
        "assert(known[arude.info.platform])",
        "platform"));
    }

    THEN("arude.time has a clock that never goes back, and the wall clock")
    {
      REQUIRE_NOTHROW(lua.run(
        "local a = arude.time.now() local b = arude.time.now() assert(b >= a);"
        "assert(arude.time.wall() > 1.7e9)",
        "time"));
    }

    THEN("arude.traceback works as debug.traceback, and with xpcall")
    {
      REQUIRE_NOTHROW(lua.run(
        "assert(arude.traceback('msg'):find('^msg\\nstack traceback'));"
        "assert(arude.traceback():find('^stack traceback'));"
        "assert(type(arude.traceback('msg', 50)) == 'string');"
        "local object = {} assert(arude.traceback(object) == object);"
        "local ok, err = xpcall(function() error('deep') end, arude.traceback);"
        "assert(not ok and err:find('deep') and err:find('stack traceback'))",
        "traceback"));
    }

    THEN("arude.enum.name finds the name a value has")
    {
      REQUIRE_NOTHROW(lua.run(
        "local mode = {none = 0, one = 1, all = 2};"
        "assert(arude.enum.name(mode, 2) == 'all'); assert(arude.enum.name(mode, 9) == nil);"
        "assert(not pcall(arude.enum.name, 'mode', 1)); assert(not pcall(arude.enum.name, mode))",
        "enum"));
    }

    THEN("warn() is gone; arude.log.warn takes its place")
    {
      REQUIRE_NOTHROW(lua.run("assert(warn == nil)", "warn"));
    }
  }
}

SCENARIO("The base library is described in the registry", "[script][base]")
{
  GIVEN("a context")
  {
    auto options = arude::script::context_options{};
    options.application = arude::script::application_info{.name = "amps", .version = "1.2.3", .api_level = 4};
    const auto lua = arude::script::context::create(std::move(options));
    const auto& bindings = lua.bindings();

    THEN("the parts written in C++ are described as they were bound")
    {
      const auto* const arude_module = bindings.find("arude");
      REQUIRE(arude_module != nullptr);
      REQUIRE(arude_module->kind == arude::script::element_kind::module);
      REQUIRE_FALSE(arude_module->doc.empty());

      const auto* const info = bindings.find("arude.log.info");
      REQUIRE(info != nullptr);
      REQUIRE(info->kind == arude::script::element_kind::function);
      REQUIRE(info->parameters.size() == 2);
      REQUIRE(info->parameters[0].name == "channel");
      REQUIRE(info->parameters[0].type == "string");
      REQUIRE(info->variadic);

      const auto* const now = bindings.find("arude.time.now");
      REQUIRE(now != nullptr);
      REQUIRE(now->results == std::vector<std::string>{"number"});

      const auto* const name = bindings.find("arude.info.name");
      REQUIRE(name != nullptr);
      REQUIRE(name->kind == arude::script::element_kind::value);
      REQUIRE(name->literal == R"("amps")");
    }

    THEN("the parts written in Lua are described by their annotations")
    {
      const auto* const table = bindings.find("arude.table");
      REQUIRE(table != nullptr);
      REQUIRE(table->doc == "Copying, comparing, merging and protecting tables.");

      const auto* const deep_copy = bindings.find("arude.table.deep_copy");
      REQUIRE(deep_copy != nullptr);
      REQUIRE(deep_copy->doc.starts_with(
        "Copies a value and every table it holds, keeping shared and cyclic tables "
        "shared and cyclic in the copy."));
      REQUIRE(deep_copy->parameters.size() == 1);
      REQUIRE(deep_copy->parameters[0].type == "any");
      REQUIRE(deep_copy->results == std::vector<std::string>{"any"});

      const auto* const join = bindings.find("arude.string.join");
      REQUIRE(join != nullptr);
      REQUIRE(join->parameters.size() == 2);
      REQUIRE(join->parameters[0].type == "any[]");
      REQUIRE(join->parameters[1].name == "separator");
      REQUIRE(join->parameters[1].type == "string?");
      REQUIRE(join->results == std::vector<std::string>{"string"});
    }
  }
}

SCENARIO("Annotations are read the same whatever the line endings", "[script][base]")
{
  GIVEN("a Lua file checked out with Windows line endings")
  {
    static constexpr auto source = std::string_view{"--- demo.lines: what it does.\r\n"
                                                    "\r\n"
                                                    "---Counts something.\r\n"
                                                    "---@param text string\r\n"
                                                    "---@return integer\r\n"
                                                    "function M.count(text)\r\n"};
    auto bindings = arude::script::registry{};
    arude::script::detail::describe_lua_module(bindings, "demo.lines", source);

    THEN("no carriage return reaches a descriptor")
    {
      REQUIRE(bindings.find("demo.lines")->doc == "What it does.");
      const auto* const count = bindings.find("demo.lines.count");
      REQUIRE(count != nullptr);
      REQUIRE(count->doc == "Counts something.");
      REQUIRE(count->parameters.size() == 1);
      REQUIRE(count->parameters[0].type == "string");
      REQUIRE(count->results == std::vector<std::string>{"integer"});
    }
  }
}

SCENARIO("A C++ exception thrown under Lua becomes a Lua error", "[script][base]")
{
  GIVEN("functions that throw, wrapped as Lua sees them")
  {
    THEN("an arude::exception and a std::exception both arrive with their report")
    {
      REQUIRE(error_of_call(&arude::script::detail::guarded<&throw_arude>).contains("arude exception from C++"));
      REQUIRE(error_of_call(&arude::script::detail::guarded<&throw_std>).contains("std exception from C++"));
    }
  }
}
