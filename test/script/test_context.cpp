///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::script::context: running chunks, the sandbox, and the memory and
/// time budgets. Checks inside Lua are made with assert(), whose failure
/// arrives here as a runtime error carrying the line that failed.
///

#include "arude/script/context.hpp"
#include "arude/script/context_options.hpp"
#include "arude/script/script_error.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstddef>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

namespace
{

///
/// Runs code and returns the error it raised.
/// \param lua The context.
/// \param code The chunk.
/// \return The exception; a default-constructed one is never returned, since
///         the test fails if nothing was thrown.
///
auto error_of(arude::script::context& lua, const std::string_view code) -> arude::script::exception_t
{
  try
  {
    lua.run(code, "test");
  }
  catch(const arude::script::exception_t& ex)
  {
    return ex;
  }
  FAIL("the chunk raised no error");
  return arude::script::exception_t{"unreachable", arude::script::script_error::runtime};
}

} // namespace

SCENARIO("A context runs chunks in an environment that persists", "[script][context]")
{
  GIVEN("a context with the default options")
  {
    auto lua = arude::script::context::create();

    THEN("it reports its options and holds some memory")
    {
      REQUIRE(lua.options().memory_limit == arude::script::context_options::default_memory_limit);
      REQUIRE(lua.options().time_limit == arude::script::context_options::default_time_limit);
      REQUIRE(lua.memory_used() > 0);
    }

    WHEN("one chunk sets a variable and another reads it")
    {
      lua.run("greeting = 'hello'", "first");

      THEN("the second sees it, and it went to the environment, not the globals")
      {
        REQUIRE_NOTHROW(lua.run("assert(greeting == 'hello'); assert(rawget(_G, 'greeting') == nil)", "second"));
      }
    }
  }
}

SCENARIO("A context reports what goes wrong as a script_error", "[script][context]")
{
  GIVEN("a context")
  {
    auto lua = arude::script::context::create();

    WHEN("a chunk does not parse")
    {
      const auto ex = error_of(lua, "this is not lua");

      THEN("it is a syntax error naming the chunk")
      {
        REQUIRE(ex.data() == arude::script::script_error::syntax);
        REQUIRE(ex.str().contains("test"));
      }
    }

    WHEN("a chunk is precompiled bytecode")
    {
      const auto ex = error_of(lua, "\x1bLua");

      THEN("it is refused as a syntax error")
      {
        REQUIRE(ex.data() == arude::script::script_error::syntax);
      }
    }

    WHEN("a chunk raises an error")
    {
      const auto ex = error_of(lua, "error('broken')");

      THEN("it is a runtime error with the message and a traceback")
      {
        REQUIRE(ex.data() == arude::script::script_error::runtime);
        REQUIRE(ex.str().contains("broken"));
        REQUIRE(ex.str().contains("stack traceback"));
      }
    }

    WHEN("a chunk raises an error object that is not a string")
    {
      const auto ex = error_of(lua, "error(setmetatable({}, {__tostring = function() return 'described' end}))");

      THEN("the object's description is the message")
      {
        REQUIRE(ex.data() == arude::script::script_error::runtime);
        REQUIRE(ex.str().contains("described"));
      }
    }

    WHEN("an error has gone by")
    {
      std::ignore = error_of(lua, "error('first')");

      THEN("the context runs the next chunk as before")
      {
        REQUIRE_NOTHROW(lua.run("assert(1 + 1 == 2)", "after"));
      }
    }
  }
}

SCENARIO("Scripts cannot reach what the sandbox leaves out", "[script][context][sandbox]")
{
  GIVEN("a context")
  {
    auto lua = arude::script::context::create();

    THEN("io, debug, package and the file and collector functions are absent; require is the sandbox's own")
    {
      REQUIRE_NOTHROW(lua.run(
        "assert(io == nil); assert(debug == nil); assert(package == nil);"
        "assert(dofile == nil); assert(loadfile == nil); assert(collectgarbage == nil);"
        "assert(string.dump == nil); assert(type(require) == 'function')",
        "absent"));
    }

    THEN("os only tells the time")
    {
      REQUIRE_NOTHROW(lua.run(
        "assert(type(os.time()) == 'number'); assert(type(os.clock()) == 'number');"
        "assert(type(os.date('%Y')) == 'string');"
        "assert(os.getenv == nil); assert(os.execute == nil); assert(os.remove == nil); assert(os.exit == nil)",
        "os"));
    }

    THEN("the libraries scripts need are there")
    {
      REQUIRE_NOTHROW(lua.run(
        "assert(string.upper('a') == 'A'); assert(table.concat({1, 2}) == '12'); assert(math.max(1, 2) == 2);"
        "assert(utf8.char(72) == 'H'); assert(coroutine.wrap(function() return 3 end)() == 3)",
        "present"));
    }

    THEN("setmetatable refuses a finalizer, which the time limit could not stop, and works otherwise")
    {
      REQUIRE_NOTHROW(lua.run(
        "local ok, err = pcall(setmetatable, {}, {__gc = function() while true do end end});"
        "assert(not ok and err:find('__gc'));"
        "local t = setmetatable({}, {__index = function() return 'fallback' end}); assert(t.anything == 'fallback');"
        "local late = {}; setmetatable({}, late); late.__gc = function() while true do end end",
        "setmetatable"));
    }

    THEN("load runs text in the scripts' environment, and refuses bytecode")
    {
      REQUIRE_NOTHROW(lua.run(
        "secret = 42; assert(load('return secret')() == 42);"
        "assert(load('return secret', 'given', 't', {secret = 7})() == 7);"
        "local chunk, err = load(string.char(27) .. 'Lua'); assert(chunk == nil and err:find('binary'));"
        "local forced = load('return 1', 'forced', 'b'); assert(forced() == 1)",
        "load"));
    }
  }
}

SCENARIO("A context holds scripts to its memory limit", "[script][context][budget]")
{
  GIVEN("a context allowed one MiB")
  {
    auto options = arude::script::context_options{};
    options.memory_limit = std::size_t{1024} * 1024;
    auto lua = arude::script::context::create(std::move(options));

    WHEN("a script tries to hold far more")
    {
      const auto ex = error_of(lua, "local t = {} for i = 1, 1e8 do t[i] = i end");

      THEN("it is a memory error, and the memory is back under the limit afterwards")
      {
        REQUIRE(ex.data() == arude::script::script_error::memory);
        REQUIRE(lua.memory_used() <= lua.options().memory_limit);
      }
    }

    WHEN("a chunk is too big to even load")
    {
      const auto code = std::string{"return '"} + std::string(std::size_t{2} * 1024 * 1024, 'x') + "'";

      THEN("loading it is a memory error, not a syntax error")
      {
        try
        {
          lua.run(code, "huge");
          FAIL("the chunk loaded");
        }
        catch(const arude::script::exception_t& ex)
        {
          REQUIRE(ex.data() == arude::script::script_error::memory);
        }
      }
    }

    WHEN("a script catches the memory error itself")
    {
      THEN("it carries on, within the limit")
      {
        REQUIRE_NOTHROW(lua.run("local ok = pcall(string.rep, 'x', 1e8); assert(not ok)", "caught"));
      }
    }
  }

  GIVEN("a limit too small for the state itself")
  {
    auto options = arude::script::context_options{};
    options.memory_limit = 64;

    THEN("creating the context fails with a memory error")
    {
      try
      {
        std::ignore = arude::script::context::create(std::move(options));
        FAIL("the context was created");
      }
      catch(const arude::script::exception_t& ex)
      {
        REQUIRE(ex.data() == arude::script::script_error::memory);
      }
    }
  }

  GIVEN("a context without a memory limit")
  {
    auto options = arude::script::context_options{};
    options.memory_limit = 0;
    auto lua = arude::script::context::create(std::move(options));

    THEN("a script may hold more than the default limit")
    {
      REQUIRE_NOTHROW(lua.run("local s = string.rep('x', 80 * 1024 * 1024); assert(#s == 80 * 1024 * 1024)", "big"));
    }
  }
}

SCENARIO("A context holds scripts to its time limit", "[script][context][budget]")
{
  GIVEN("a context allowing 50 milliseconds per call")
  {
    auto options = arude::script::context_options{};
    options.time_limit = std::chrono::milliseconds{50};
    auto lua = arude::script::context::create(std::move(options));

    WHEN("a script never finishes")
    {
      const auto ex = error_of(lua, "while true do end");

      THEN("it is stopped with a timeout")
      {
        REQUIRE(ex.data() == arude::script::script_error::timeout);
        REQUIRE(ex.str().contains("script ran too long"));
      }
    }

    WHEN("a script catches the timeout and tries to keep going")
    {
      const auto ex = error_of(lua, "while true do pcall(function() while true do end end) end");

      THEN("it is stopped all the same")
      {
        REQUIRE(ex.data() == arude::script::script_error::timeout);
      }
    }

    WHEN("a script catches the timeout in a coroutine and tries to keep going")
    {
      const auto ex =
        error_of(lua, "while true do coroutine.resume(coroutine.create(function() while true do end end)) end");

      THEN("it is stopped all the same")
      {
        REQUIRE(ex.data() == arude::script::script_error::timeout);
      }
    }

    WHEN("a call has timed out")
    {
      std::ignore = error_of(lua, "while true do end");

      THEN("the next call gets a time limit of its own")
      {
        REQUIRE_NOTHROW(lua.run("local n = 0 for i = 1, 1000 do n = n + i end", "after"));
      }
    }
  }

  GIVEN("a context without a time limit")
  {
    auto options = arude::script::context_options{};
    options.time_limit = std::chrono::milliseconds::zero();
    auto lua = arude::script::context::create(std::move(options));

    THEN("a script runs to its end")
    {
      REQUIRE_NOTHROW(lua.run("local n = 0 for i = 1, 1e6 do n = n + i end assert(n > 0)", "unlimited"));
    }
  }
}

SCENARIO("A context can be moved", "[script][context]")
{
  GIVEN("a context with some state")
  {
    auto lua = arude::script::context::create();
    lua.run("kept = 'yes'", "setup");

    WHEN("it is moved into another, and then assigned to a third")
    {
      auto moved = std::move(lua);
      auto assigned = arude::script::context::create();
      assigned = std::move(moved);

      THEN("the state came along")
      {
        REQUIRE_NOTHROW(assigned.run("assert(kept == 'yes')", "check"));
      }
    }
  }
}
