///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::script::engine: the core thread, posting and calling from other
/// threads, the rule that the GUI thread never waits, and stopping.
///

#include "arude/log.hpp"
#include "arude/script/context.hpp"
#include "arude/script/engine.hpp"
#include "arude/script/gui_dispatcher.hpp"
#include "arude/script/script_error.hpp"
#include "arude/sigslot/scoped_connection.hpp"
#include "test/helpers/log_recorder.hpp"
#include "test/script/helpers/fake_dispatcher.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace
{

///
/// \param error What a call should fail with.
/// \param call The call.
/// \return Whether it failed so.
///
auto fails_with(const arude::script::script_error error, auto&& call) -> bool
{
  try
  {
    call();
  }
  catch(const arude::script::exception_t& ex)
  {
    return ex.data() == error;
  }
  return false;
}

} // namespace

SCENARIO("An engine runs work on its core thread", "[script][engine]")
{
  GIVEN("a started engine")
  {
    auto lua = arude::script::engine::start();

    THEN("call() runs work there and returns its result")
    {
      REQUIRE_FALSE(lua.is_core_thread());
      REQUIRE(lua.call([&lua](arude::script::context&) -> bool { return lua.is_core_thread(); }));
      REQUIRE(lua.call([](arude::script::context& core) -> std::string { return core.evaluate("40 + 2"); }) == "42");
      REQUIRE_NOTHROW(lua.call([](arude::script::context& core) -> void { core.run("value = 1", "setup"); }));
      REQUIRE(lua.options().call_timeout == arude::script::engine_options::default_call_timeout);
      REQUIRE(lua.gui() == nullptr);
    }

    THEN("what the work throws is thrown from call()")
    {
      REQUIRE(fails_with(
        arude::script::script_error::runtime,
        [&lua] -> void
        { lua.call([](arude::script::context& core) -> void { core.run("error('inside')", "fails"); }); }));
      REQUIRE_THROWS_AS(
        lua.call([](arude::script::context&) -> int { throw std::runtime_error{"plain"}; }), std::runtime_error);
    }

    THEN("a call made on the core thread runs at once instead of waiting for itself")
    {
      const auto nested = lua.call(
        [&lua](arude::script::context&) -> std::string
        { return lua.call([](arude::script::context& core) -> std::string { return core.evaluate("'nested'"); }); });
      REQUIRE(nested == "\"nested\"");
    }

    WHEN("several threads post work at once")
    {
      lua.call([](arude::script::context& core) -> void { core.run("count = 0", "setup"); });
      {
        auto threads = std::vector<std::jthread>{};
        for(auto thread = 0; thread < 4; ++thread)
        {
          threads.emplace_back(
            [&lua] -> void
            {
              for(auto task = 0; task < 100; ++task)
              {
                lua.post([](arude::script::context& core) -> void { core.run("count = count + 1", "count"); });
              }
            });
        }
      }

      THEN("each task runs once, one at a time")
      {
        REQUIRE(lua.call([](arude::script::context& core) -> std::string { return core.evaluate("count"); }) == "400");
      }
    }
  }
}

SCENARIO("A task that fails is logged, and the core thread carries on", "[script][engine]")
{
  GIVEN("an engine, and tasks that throw")
  {
    const auto records = test_helpers::log_recorder{};
    {
      const auto session = arude::log_session::start(test_helpers::callback_log_config());
      auto lua = arude::script::engine::start();
      lua.post([](arude::script::context& core) -> void { core.run("error('posted failure')", "posted"); });
      lua.post([](arude::script::context&) -> void { throw std::runtime_error{"plain failure"}; });
      REQUIRE(
        lua.call([](arude::script::context& core) -> std::string { return core.evaluate("'still running'"); }) ==
        "\"still running\"");
    }

    THEN("each failure is on the arude.script channel, at error")
    {
      const auto failures = records.on("arude.script");
      REQUIRE(failures.size() == 2);
      REQUIRE(failures.at(0).level == arude::log_level::error);
      REQUIRE(failures.at(0).message.contains("posted failure"));
      REQUIRE(failures.at(1).message.contains("plain failure"));
    }
  }
}

SCENARIO("call() waits for the core thread only so long", "[script][engine]")
{
  GIVEN("an engine that waits 50 milliseconds for a call")
  {
    auto options = arude::script::engine_options{};
    options.call_timeout = std::chrono::milliseconds{50};
    auto lua = arude::script::engine::start(std::move(options));

    WHEN("the core thread is busy for longer")
    {
      const auto timed_out = fails_with(
        arude::script::script_error::timeout,
        [&lua] -> void
        {
          lua.call(
            [](arude::script::context&) -> void { std::this_thread::sleep_for(std::chrono::milliseconds{300}); });
        });

      THEN("the call gives up, and the engine still works afterwards")
      {
        REQUIRE(timed_out);
        // The busy task still runs to its end; the next call waits behind it.
        std::this_thread::sleep_for(std::chrono::milliseconds{400});
        REQUIRE(lua.call([](arude::script::context& core) -> std::string { return core.evaluate("1"); }) == "1");
      }
    }
  }
}

SCENARIO("The GUI thread never waits for the core thread", "[script][engine]")
{
  GIVEN("an engine whose GUI thread is this one")
  {
    const auto dispatcher = std::make_shared<test_helpers::fake_dispatcher>();
    auto options = arude::script::engine_options{};
    options.gui = dispatcher;
    auto lua = arude::script::engine::start(std::move(options));

    THEN("call() refuses here, and post() works")
    {
      REQUIRE(lua.gui() == dispatcher.get());
      REQUIRE(fails_with(
        arude::script::script_error::would_block,
        [&lua] -> void { lua.call([](arude::script::context&) -> int { return 1; }); }));
      auto done = std::atomic<bool>{false};
      lua.post([&done](arude::script::context&) -> void { done.store(true); });
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{5};
      while(!done.load() && std::chrono::steady_clock::now() < deadline)
      {
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
      }
      REQUIRE(done.load());
    }

    THEN("another thread may still call, and work for the GUI thread waits there until it runs")
    {
      auto answer = std::string{};
      std::jthread{
        [&lua, &answer] -> void
        {
          answer = lua.call(
            [&lua](arude::script::context& core) -> std::string
            {
              lua.gui()->post([] -> void {});
              return core.evaluate("'from a worker'");
            });
        }}
        .join();
      REQUIRE(answer == "\"from a worker\"");
      REQUIRE(dispatcher->pending() == 1);
      dispatcher->run_pending();
      REQUIRE(dispatcher->pending() == 0);
    }
  }
}

SCENARIO("A stopped engine runs nothing more", "[script][engine]")
{
  GIVEN("an engine that has been stopped")
  {
    auto lua = arude::script::engine::start();
    lua.stop();
    lua.stop();

    THEN("posted work is dropped, and a call fails at once")
    {
      auto ran = std::atomic<bool>{false};
      lua.post([&ran](arude::script::context&) -> void { ran.store(true); });
      REQUIRE(fails_with(
        arude::script::script_error::stopped,
        [&lua] -> void { lua.call([](arude::script::context&) -> int { return 1; }); }));
      REQUIRE_FALSE(ran.load());
    }
  }
}

SCENARIO("An engine can be moved, and fails to start as a context does", "[script][engine]")
{
  GIVEN("a started engine")
  {
    auto lua = arude::script::engine::start();

    WHEN("it is moved, and another is moved over it")
    {
      auto moved = std::move(lua);
      auto replaced = arude::script::engine::start();
      replaced = std::move(moved);

      THEN("the core thread and state came along")
      {
        REQUIRE(
          replaced.call([](arude::script::context& core) -> std::string { return core.evaluate("2 * 21"); }) == "42");
      }
    }
  }

  GIVEN("options too small for a state")
  {
    auto options = arude::script::engine_options{};
    options.context.memory_limit = 64;

    THEN("starting fails with a memory error")
    {
      REQUIRE(fails_with(
        arude::script::script_error::memory,
        [&options] -> void { std::ignore = arude::script::engine::start(std::move(options)); }));
    }
  }
}

SCENARIO("An engine announces the failures it isolates", "[script][engine]")
{
  GIVEN("an engine with a slot on script_failed")
  {
    // The failures are logged too; the session takes them, so they reach no
    // other test, and outlives the engine, which may still be logging.
    const auto records = test_helpers::log_recorder{};
    const auto session = arude::log_session::start(test_helpers::callback_log_config());
    auto lua = arude::script::engine::start();
    auto failures = std::vector<std::pair<std::string, std::string>>{};
    auto mutex = std::mutex{};
    const auto connection = arude::sigslot::scoped_connection{lua.sigs().script_failed.connect(
      [&failures, &mutex](const std::string& where, const std::string& message) -> void
      {
        const auto lock = std::scoped_lock{mutex};
        failures.emplace_back(where, message);
      })};

    WHEN("a script's callback raises an error, and a task throws")
    {
      lua.post(
        [](arude::script::context& core) -> void
        {
          core.run(
            "local sig = arude.signals.new('demo.changed') sig:connect(function() error('boom') end) sig:emit()",
            "failing");
        });
      lua.post([](arude::script::context&) -> void { throw std::runtime_error{"plain failure"}; });
      std::ignore = lua.call([](arude::script::context& core) -> std::string { return core.evaluate("1"); });

      THEN("both are announced, on the core thread, with what failed")
      {
        const auto lock = std::scoped_lock{mutex};
        REQUIRE(failures.size() == 2);
        REQUIRE(failures.at(0).first == "A callback of demo.changed");
        REQUIRE(failures.at(0).second.starts_with("failing:1: boom"));
        REQUIRE(failures.at(1).first == "A task on the core thread");
        REQUIRE(failures.at(1).second.contains("plain failure"));
      }
    }

    WHEN("a slot of script_failed throws in turn")
    {
      const auto thrower = arude::sigslot::scoped_connection{lua.sigs().script_failed.connect(
        [](const std::string&, const std::string&) -> void { throw std::runtime_error{"slot failure"}; })};
      lua.post([](arude::script::context&) -> void { throw std::runtime_error{"task failure"}; });

      THEN("the engine carries on")
      {
        REQUIRE(lua.call([](arude::script::context& core) -> std::string { return core.evaluate("2"); }) == "2");
        REQUIRE(std::as_const(lua).sigs().script_failed.size() == 2);
      }
    }
  }
}
