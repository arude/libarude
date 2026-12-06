///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// module_builder::signal(): C++ signals scripts connect to, emitted on the
/// context's thread and on others, waiting and coalescing, timeouts, the GUI
/// thread, teardown, emitting from Lua, deprecation and the stubs. Checks
/// inside Lua are made with assert().
///

#include "arude/log.hpp"
#include "arude/script/bind.hpp"
#include "arude/script/context.hpp"
#include "arude/script/context_options.hpp"
#include "arude/script/engine.hpp"
#include "arude/script/generate_stubs.hpp"
#include "arude/script/signal_options.hpp"
#include "arude/sigslot/collector.hpp"
#include "arude/sigslot/sig.hpp"
#include "arude/sigslot/thread_policy.hpp"
#include "test/helpers/log_recorder.hpp"
#include "test/script/helpers/fake_dispatcher.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <format>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace
{

///
/// A signal emitted on other threads.
///
template<typename Signature, typename Collector = arude::sigslot::default_collector_policy_t>
using shared_sig_t = arude::sigslot::sig<Signature, Collector, arude::sigslot::multi_thread>;

///
/// Runs a script on an engine's core thread.
/// \param lua The engine.
/// \param code The script.
///
auto run_on(arude::script::engine& lua, const std::string& code) -> void
{
  lua.call([&code](arude::script::context& core) -> void { core.run(code, "test"); });
}

///
/// Evaluates an expression on an engine's core thread.
/// \param lua The engine.
/// \param code The expression.
/// \return Its value, as context::evaluate() gives it.
///
auto evaluate_on(arude::script::engine& lua, const std::string& code) -> std::string
{
  return lua.call([&code](arude::script::context& core) -> std::string { return core.evaluate(code); });
}

///
/// Posts work to an engine's core thread and waits for its result, as call()
/// does, but allowed on the GUI thread, which call() refuses.
/// \param lua The engine.
/// \param work The work.
/// \return What it returned.
///
auto post_and_wait(arude::script::engine& lua, std::function<std::string(arude::script::context&)> work) -> std::string
{
  const auto promise = std::make_shared<std::promise<std::string>>();
  auto result = promise->get_future();
  lua.post([promise, work = std::move(work)](arude::script::context& core) -> void { promise->set_value(work(core)); });
  return result.get();
}

///
/// A bundle of signals, as a component's sigs() returns.
///
struct player_sigs final
{
  arude::sigslot::sig<void(std::string)> file_loaded;
  arude::sigslot::sig<bool(int), arude::sigslot::all_of> close_requested;
  arude::sigslot::sig<void(int)> seek_requested;
};

} // namespace

SCENARIO("A whole bundle of signals is bound at once", "[script][bound_signals]")
{
  GIVEN("a bundle bound whole, one of its signals bound first with an option")
  {
    auto sigs = player_sigs{};
    auto lua = arude::script::context::create();
    arude::script::module(lua, "player")
      .signal("seek_requested", sigs.seek_requested, arude::script::emittable)
      .signals(sigs)
      .doc("Return false to keep the player open.");

    THEN("every member is a signal under its name, and the one bound first keeps its option")
    {
      lua.run(
        "player.sigs.file_loaded:connect(function(path) loaded = path end);"
        "player.sigs.close_requested:connect(function(code) return code ~= 1 end);"
        "assert(not pcall(player.sigs.file_loaded.emit, player.sigs.file_loaded, 'x'));"
        "player.sigs.seek_requested:emit(3)",
        "bundle");
      sigs.file_loaded("song.mp3");
      REQUIRE(lua.evaluate("loaded") == "\"song.mp3\"");
      REQUIRE_FALSE(sigs.close_requested(1));
      REQUIRE(sigs.close_requested(2));
    }

    THEN("the documenting calls apply to the last member")
    {
      REQUIRE(
        arude::script::generate_stubs(lua.bindings())
          .contains(
            "---Return false to keep the player open.\n---Callbacks are called as fun(arg1: integer): "
            "boolean.\n---@type arude.signal\nplayer.sigs.close_requested = {}\n"));
    }
  }
}

SCENARIO("A signal emitted on the context's thread reaches the Lua callbacks at once", "[script][bound_signals]")
{
  GIVEN("a context with a void signal and a query bound")
  {
    auto changed = arude::sigslot::sig<void(int, std::string)>{};
    auto closing = arude::sigslot::sig<bool(std::string), arude::sigslot::all_of>{};
    auto counted = arude::sigslot::sig<int(), arude::sigslot::sum>{};
    auto lua = arude::script::context::create();
    arude::script::module(lua, "demo")
      .signal("changed", changed)
      .doc("Something changed.")
      .signal("closing", closing)
      .params("reason")
      .signal("counted", counted);

    THEN("the callbacks run during the emission, with the arguments")
    {
      lua.run("seen = {} demo.sigs.changed:connect(function(n, s) seen[#seen + 1] = s .. n end)", "connect");
      changed(7, "seven");
      changed(8, "eight");
      REQUIRE(lua.evaluate("table.concat(seen, ',')") == "\"seven7,eight8\"");
    }

    THEN("a query folds the answers with the signal's collector")
    {
      REQUIRE(closing("quit"));
      lua.run(
        "demo.sigs.closing:connect(function(reason) return reason == 'quit' end);"
        "demo.sigs.closing:connect(function() end)",
        "connect");
      REQUIRE(closing("quit"));
      REQUIRE_FALSE(closing("crash"));
    }

    THEN("an answer of the wrong type is reported and left out")
    {
      const auto records = test_helpers::log_recorder{};
      {
        const auto session = arude::log_session::start(test_helpers::callback_log_config());
        lua.run(
          "demo.sigs.counted:connect(function() return 'many' end);"
          "demo.sigs.counted:connect(function() return 4 end)",
          "connect");
        REQUIRE(counted() == 4);
      }
      const auto failures = records.on("lua");
      REQUIRE(failures.size() == 1);
      REQUIRE(
        failures[0].message ==
        "A callback of demo.sigs.counted failed: it returned a value of type string, not integer");
    }

    THEN("scripts cannot emit it, nor replace it")
    {
      REQUIRE_NOTHROW(lua.run(
        "local ok, err = pcall(demo.sigs.changed.emit, demo.sigs.changed, 1, 'x');"
        "assert(not ok and err:find('cannot be emitted by scripts'));"
        "assert(not pcall(function() demo.sigs.changed = nil end));"
        "assert(tostring(demo.sigs.changed) == 'signal demo.sigs.changed')",
        "misuse"));
    }

    THEN("it is recorded, and the stubs declare it with the shape of its callbacks")
    {
      const auto stubs = arude::script::generate_stubs(lua.bindings());
      REQUIRE(stubs.contains(
        "---Something changed.\n---Callbacks are called as fun(arg1: integer, arg2: string).\n"
        "---@type arude.signal\ndemo.sigs.changed = {}\n"));
      REQUIRE(stubs.contains("---Callbacks are called as fun(reason: string): boolean.\n"));
      REQUIRE(stubs.contains("---The signals of demo.\n---@class demo.sigs\n"));
      REQUIRE(stubs.find("demo.sigs = {}") < stubs.find("demo.sigs.changed = {}"));
    }
  }
}

SCENARIO("A failing callback of a bound signal is reported, and the others still run", "[script][bound_signals]")
{
  GIVEN("a bound signal with a failing callback between two good ones")
  {
    const auto records = test_helpers::log_recorder{};
    auto changed = arude::sigslot::sig<void()>{};
    auto lua = arude::script::context::create();
    arude::script::module(lua, "demo").signal("changed", changed);
    lua.run(
      "calls = 0 local sig = demo.sigs.changed;"
      "sig:connect(function() calls = calls + 1 end);"
      "sig:connect(function() error('boom') end);"
      "sig:connect(function() calls = calls + 1 end)",
      "isolation");
    {
      const auto session = arude::log_session::start(test_helpers::callback_log_config());
      changed();
    }

    THEN("both good callbacks ran, and the failure is logged with its traceback")
    {
      REQUIRE(lua.evaluate("calls") == "2");
      const auto failures = records.on("lua");
      REQUIRE(failures.size() == 1);
      REQUIRE(failures[0].message.starts_with("A callback of demo.sigs.changed failed: isolation:1: boom"));
      REQUIRE(failures[0].message.contains("stack traceback"));
    }
  }
}

SCENARIO("A delivery that runs too long is stopped and reported", "[script][bound_signals]")
{
  GIVEN("a context with a short time limit, and a bound signal with an endless callback")
  {
    const auto records = test_helpers::log_recorder{};
    auto changed = arude::sigslot::sig<void()>{};
    auto options = arude::script::context_options{};
    options.time_limit = std::chrono::milliseconds{50};
    auto lua = arude::script::context::create(options);
    arude::script::module(lua, "demo").signal("changed", changed);
    lua.run("demo.sigs.changed:connect(function() while true do end end)", "endless");
    {
      const auto session = arude::log_session::start(test_helpers::callback_log_config());
      changed();
    }

    THEN("the emission returns, the delivery is reported, and the context still runs scripts")
    {
      const auto failures = records.on("lua");
      REQUIRE_FALSE(failures.empty());
      REQUIRE(failures.back().message == "The delivery of demo.sigs.changed failed: script ran too long");
      REQUIRE(lua.evaluate("1 + 1") == "2");
    }
  }
}

SCENARIO("A signal emitted on another thread reaches the Lua callbacks on the context's", "[script][bound_signals]")
{
  GIVEN("a context on its own, with a void signal and a coalescing one")
  {
    auto changed = shared_sig_t<void(int)>{};
    auto moved = shared_sig_t<void(double)>{};
    auto lua = arude::script::context::create();
    arude::script::module(lua, "demo").signal("changed", changed).signal("moved", moved, arude::script::coalesce);
    lua.run(
      "changes, moves = {}, {};"
      "demo.sigs.changed:connect(function(n) changes[#changes + 1] = n end);"
      "demo.sigs.moved:connect(function(x) moves[#moves + 1] = x end)",
      "connect");

    WHEN("both are emitted three times on another thread")
    {
      std::jthread{
        [&changed, &moved] -> void
        {
          for(auto step = 1; step <= 3; ++step)
          {
            changed(step);
            moved(step * 0.5);
          }
        }}
        .join();

      THEN("nothing is called until the owner runs what is pending")
      {
        REQUIRE(lua.evaluate("#changes + #moves") == "0");
        REQUIRE(lua.run_pending() == 4);
        REQUIRE(lua.evaluate("table.concat(changes, ',')") == "\"1,2,3\"");
      }

      THEN("the coalescing signal delivers only the latest emission")
      {
        std::ignore = lua.run_pending();
        REQUIRE(lua.evaluate("#moves == 1 and moves[1]") == "1.5");
      }
    }
  }
}

SCENARIO("A waiting sender gives up after its timeout", "[script][bound_signals]")
{
  GIVEN("a context whose owner is not running what is pending, and a waiting signal")
  {
    const auto records = test_helpers::log_recorder{};
    auto counted = shared_sig_t<int(), arude::sigslot::sum>{};
    auto lua = arude::script::context::create();
    arude::script::module(lua, "demo")
      .signal("counted", counted, arude::script::timeout{std::chrono::milliseconds{20}});
    lua.run("calls = 0 demo.sigs.counted:connect(function() calls = calls + 1 return 5 end)", "connect");

    WHEN("it is emitted on another thread")
    {
      auto result = -1;
      {
        const auto session = arude::log_session::start(test_helpers::callback_log_config());
        std::jthread{[&counted, &result] -> void { result = counted(); }}.join();
      }

      THEN("the sender has the result of no callbacks, and a warning is logged")
      {
        REQUIRE(result == 0);
        const auto warnings = records.on("lua");
        REQUIRE(warnings.size() == 1);
        REQUIRE(warnings[0].level == arude::log_level::warn);
        REQUIRE(warnings[0].message.starts_with("demo.sigs.counted gave up waiting for its Lua callbacks after 20ms"));
      }

      THEN("the callbacks are skipped when the delivery finally runs")
      {
        REQUIRE(lua.run_pending() == 1);
        REQUIRE(lua.evaluate("calls") == "0");
      }
    }
  }
}

SCENARIO("An engine answers waiting signals from its core thread", "[script][bound_signals]")
{
  GIVEN("an engine with a query and a waiting void signal bound")
  {
    auto counted = shared_sig_t<int(), arude::sigslot::sum>{};
    auto saved = shared_sig_t<void(std::string)>{};
    auto options = arude::script::engine_options{};
    options.context.time_limit = std::chrono::milliseconds{300};
    auto lua = arude::script::engine::start(options);
    lua.call(
      [&counted, &saved](arude::script::context& core) -> void
      {
        arude::script::module(core, "demo")
          .signal("counted", counted, arude::script::no_timeout)
          .signal("saved", saved, arude::script::wait, arude::script::timeout{std::chrono::milliseconds{50}});
      });
    run_on(
      lua,
      "saved_as = nil;"
      "demo.sigs.counted:connect(function() return 2 end);"
      "demo.sigs.counted:connect(function() return 3 end);"
      "demo.sigs.saved:connect(function(name) saved_as = name end)");

    THEN("a query returns the folded answers")
    {
      REQUIRE(counted() == 5);
    }

    THEN("a waiting void signal returns once the callbacks have run")
    {
      saved("file.txt");
      REQUIRE(evaluate_on(lua, "saved_as") == "\"file.txt\"");
    }

    WHEN("a script is stuck on the core thread")
    {
      const auto records = test_helpers::log_recorder{};
      const auto session = arude::log_session::start(test_helpers::callback_log_config());
      lua.post([](arude::script::context& core) -> void { core.run("while true do end", "stuck"); });
      const auto start = std::chrono::steady_clock::now();
      saved("late.txt");
      const auto waited = std::chrono::steady_clock::now() - start;

      THEN("the waiting sender gives up after its timeout, not the script's time limit")
      {
        REQUIRE(waited < std::chrono::milliseconds{250});
        REQUIRE(evaluate_on(lua, "saved_as") == "nil");
      }
    }
  }
}

SCENARIO("A waiting signal emitted on the GUI thread returns at once", "[script][bound_signals]")
{
  GIVEN("an engine whose GUI thread is this one, with a query bound")
  {
    const auto records = test_helpers::log_recorder{};
    auto closing = shared_sig_t<bool(), arude::sigslot::all_of>{};
    auto options = arude::script::engine_options{};
    options.gui = std::make_shared<test_helpers::fake_dispatcher>();
    auto lua = arude::script::engine::start(options);
    // The GUI thread may not call(), so it posts, and waits on a future of
    // its own.
    std::ignore = post_and_wait(
      lua,
      [&closing](arude::script::context& core) -> std::string
      {
        arude::script::module(core, "demo").signal("closing", closing, arude::script::no_timeout);
        core.run("calls = 0 demo.sigs.closing:connect(function() calls = calls + 1 return false end)", "connect");
        return {};
      });

    WHEN("it is emitted here")
    {
      auto answer = false;
      {
        const auto session = arude::log_session::start(test_helpers::callback_log_config());
        answer = closing();
      }

      THEN("it calls no callbacks, answers as if there were none, and logs an error")
      {
        REQUIRE(answer);
        REQUIRE(
          post_and_wait(lua, [](arude::script::context& core) -> std::string { return core.evaluate("calls"); }) ==
          "0");
        const auto errors = records.on("lua");
        REQUIRE(errors.size() == 1);
        REQUIRE(errors[0].level == arude::log_level::error);
        REQUIRE(errors[0].message.contains("demo.sigs.closing was emitted on the GUI thread"));
      }
    }
  }
}

SCENARIO("An engine torn down mid-emission releases its senders", "[script][bound_signals]")
{
  GIVEN("a signal that waits without a timeout, emitted over and over on other threads")
  {
    auto counted = shared_sig_t<int(), arude::sigslot::sum>{};
    auto stop = std::atomic<bool>{false};
    auto emitted = std::atomic<int>{0};
    auto senders = std::vector<std::jthread>{};
    {
      auto lua = arude::script::engine::start();
      lua.call(
        [&counted](arude::script::context& core) -> void
        { arude::script::module(core, "demo").signal("counted", counted, arude::script::no_timeout); });
      run_on(lua, "demo.sigs.counted:connect(function() for i = 1, 1000 do end return 1 end)");
      for(auto sender = 0; sender < 4; ++sender)
      {
        senders.emplace_back(
          [&counted, &stop, &emitted] -> void
          {
            while(!stop)
            {
              std::ignore = counted();
              ++emitted;
            }
          });
      }
      while(emitted < 100)
      {
        std::this_thread::yield();
      }
    }

    WHEN("the engine goes")
    {
      stop = true;
      senders.clear();

      THEN("every sender returned, and the signal no longer reaches Lua")
      {
        REQUIRE(counted() == 0);
      }
    }
  }
}

SCENARIO("Scripts emit a signal bound as emittable", "[script][bound_signals]")
{
  GIVEN("an emittable signal with a C++ slot and a Lua callback")
  {
    auto requested = arude::sigslot::sig<void(int)>{};
    auto from_cpp = 0;
    const auto connection = requested.connect([&from_cpp](const int value) -> void { from_cpp = value; });
    auto lua = arude::script::context::create();
    arude::script::module(lua, "demo").signal("requested", requested, arude::script::emittable);

    WHEN("a script emits it")
    {
      lua.run(
        "from_lua = 0 demo.sigs.requested:connect(function(n) from_lua = n end);"
        "demo.sigs.requested:emit(4)",
        "emit");

      THEN("the C++ slots and the Lua callbacks run")
      {
        REQUIRE(from_cpp == 4);
        REQUIRE(lua.evaluate("from_lua") == "4");
      }
    }

    THEN("arguments of the wrong type are refused")
    {
      REQUIRE_NOTHROW(lua.run("assert(not pcall(demo.sigs.requested.emit, demo.sigs.requested, 'x'))", "refused"));
      REQUIRE(from_cpp == 0);
    }
  }
}

SCENARIO("Connecting to a deprecated bound signal warns once", "[script][bound_signals]")
{
  GIVEN("a deprecated signal")
  {
    const auto records = test_helpers::log_recorder{};
    auto changed = arude::sigslot::sig<void()>{};
    auto lua = arude::script::context::create();
    arude::script::module(lua, "demo").signal("changed", changed).deprecated(3, "demo.sigs.updated");

    WHEN("scripts connect to it twice")
    {
      {
        const auto session = arude::log_session::start(test_helpers::callback_log_config());
        lua.run("demo.sigs.changed:connect(print) demo.sigs.changed:connect(print)", "deprecated");
      }

      THEN("one warning is logged, the use is listed, and the stubs mark it")
      {
        const auto warnings = records.on("lua");
        REQUIRE(warnings.size() == 1);
        REQUIRE(warnings[0].message.contains("demo.sigs.changed"));
        REQUIRE(lua.bindings().deprecated_uses().size() == 1);
        REQUIRE(arude::script::generate_stubs(lua.bindings()).contains("use demo.sigs.updated instead"));
      }
    }
  }
}

SCENARIO("A query is answered on the answer signal, with the request's arguments", "[script][bound_signals]")
{
  GIVEN("a context with a query bound")
  {
    auto requested = arude::sigslot::sig<void(std::string)>{};
    auto answered = arude::sigslot::sig<void(bool, std::string)>{};
    auto answers = std::vector<std::string>{};
    const auto connection = answered.connect(
      [&answers](const bool keep, const std::string& path) -> void
      { answers.push_back(std::format("{} {}", keep, path)); });
    auto lua = arude::script::context::create();
    arude::script::module(lua, "demo")
      .query("close_requested", requested, answered)
      .doc("Return false to keep it open.")
      .params("path");

    THEN("a request on the context's thread is answered at once, folded by all_of")
    {
      requested("a.txt");
      lua.run("demo.sigs.close_requested:connect(function(path) return path ~= 'notes.txt' end)", "connect");
      requested("b.txt");
      requested("notes.txt");
      REQUIRE(answers == std::vector<std::string>{"true a.txt", "true b.txt", "false notes.txt"});
    }

    THEN("the stubs declare the request with the answer's type")
    {
      REQUIRE(
        arude::script::generate_stubs(lua.bindings())
          .contains(
            "---Callbacks are called as fun(path: string): boolean.\n---@type arude.signal\n"
            "demo.sigs.close_requested = {}\n"));
    }

    WHEN("a request from another thread is dropped with the context")
    {
      auto sum_requested = shared_sig_t<void(int)>{};
      auto sum_answered = arude::sigslot::sig<void(int, int)>{};
      auto sum = -1;
      const auto sum_connection =
        sum_answered.connect([&sum](const int total, [[maybe_unused]] const int request) -> void { sum = total; });
      {
        auto other = arude::script::context::create();
        arude::script::module(other, "demo").query<arude::sigslot::sum>("counted", sum_requested, sum_answered);
        other.run("demo.sigs.counted:connect(function(n) return n * 2 end)", "connect");
        std::jthread{[&sum_requested] -> void { sum_requested(3); }}.join();
        REQUIRE(sum == -1);
      }

      THEN("it is answered as if no callback had answered")
      {
        REQUIRE(sum == 0);
      }
    }
  }
}

SCENARIO("An engine answers a query from another thread on its core thread", "[script][bound_signals]")
{
  GIVEN("an engine with a query bound")
  {
    auto requested = shared_sig_t<void(int)>{};
    auto answered = shared_sig_t<void(int, int)>{};
    auto lua = arude::script::engine::start();
    auto promise = std::promise<std::pair<int, bool>>{};
    auto result = promise.get_future();
    const auto connection = answered.connect(
      [&promise, &lua](const int total, [[maybe_unused]] const int request) -> void
      { promise.set_value({total, lua.is_core_thread()}); });
    lua.call(
      [&requested, &answered](arude::script::context& core) -> void
      {
        arude::script::module(core, "demo").query<arude::sigslot::sum>("counted", requested, answered);
        core.run(
          "demo.sigs.counted:connect(function(n) return n end);"
          "demo.sigs.counted:connect(function(n) return n * 10 end)",
          "connect");
      });

    WHEN("the request is emitted here")
    {
      requested(4);

      THEN("the folded answer is emitted on the core thread")
      {
        REQUIRE(result.wait_for(std::chrono::seconds{5}) == std::future_status::ready);
        REQUIRE(result.get() == std::pair{44, true});
      }
    }
  }
}

SCENARIO("A query from the GUI thread returns at once and is answered there", "[script][bound_signals]")
{
  GIVEN("an engine whose GUI thread is this one, with a query bound")
  {
    auto requested = shared_sig_t<void(std::string)>{};
    auto answered = shared_sig_t<void(bool, std::string)>{};
    const auto dispatcher = std::make_shared<test_helpers::fake_dispatcher>();
    auto options = arude::script::engine_options{};
    options.gui = dispatcher;
    auto lua = arude::script::engine::start(options);
    auto answer = std::string{};
    const auto connection = answered.connect(
      [&answer, &dispatcher](const bool keep, const std::string& path) -> void
      { answer = std::format("{} {} {}", keep, path, dispatcher->is_gui_thread()); });
    std::ignore = post_and_wait(
      lua,
      [&requested, &answered](arude::script::context& core) -> std::string
      {
        arude::script::module(core, "demo").query("close_requested", requested, answered);
        core.run("demo.sigs.close_requested:connect(function() return false end)", "connect");
        return {};
      });

    WHEN("the request is emitted here")
    {
      requested("notes.txt");
      REQUIRE(answer.empty());

      THEN("the answer is posted to the GUI thread, and emitted when it runs")
      {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{5};
        while(dispatcher->pending() == 0 && std::chrono::steady_clock::now() < deadline)
        {
          std::this_thread::yield();
        }
        dispatcher->run_pending();
        REQUIRE(answer == "false notes.txt true");
      }
    }
  }
}
