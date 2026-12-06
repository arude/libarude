///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude.tasks and arude.timer, driven by context::run_due() on a fake
/// clock. Checks inside Lua are made with assert().
///

#include "arude/exec/context.hpp"
#include "arude/log.hpp"
#include "arude/script/bind.hpp"
#include "arude/script/context.hpp"
#include "arude/script/context_options.hpp"
#include "arude/script/generate_stubs.hpp"
#include "test/helpers/log_recorder.hpp"

#include <catch2/catch_test_macros.hpp>
#include <stdexec/execution.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <exception>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>

namespace
{

///
/// A clock the test moves by hand, and a context reading it.
///
class clocked_context final
{
public:
  ///
  /// Ctor, starting the clock at 1000 seconds.
  /// \param options The context's options, but for the clock.
  ///
  explicit clocked_context(arude::script::context_options options = {});

  ///
  /// \return The context.
  ///
  [[nodiscard]] auto lua() -> arude::script::context&;

  ///
  /// \param seconds Seconds after the clock's start.
  /// \return That time.
  ///
  [[nodiscard]] static auto at(double seconds) -> std::chrono::steady_clock::time_point;

  ///
  /// Moves the clock to a time and runs what is due.
  /// \param seconds Seconds after the clock's start.
  /// \return How many tasks and timers ran.
  ///
  auto run_until(double seconds) -> std::size_t;

private:
  std::shared_ptr<std::chrono::steady_clock::time_point> now_ =
    std::make_shared<std::chrono::steady_clock::time_point>(at(0));
  arude::script::context lua_;
};

///
///
clocked_context::clocked_context(arude::script::context_options options)
  : lua_{
      [this, &options] -> arude::script::context
      {
        options.clock = [now = now_] -> std::chrono::steady_clock::time_point { return *now; };
        return arude::script::context::create(options);
      }()}
{
}

///
///
auto clocked_context::lua() -> arude::script::context&
{
  return lua_;
}

///
///
auto clocked_context::at(const double seconds) -> std::chrono::steady_clock::time_point
{
  return std::chrono::steady_clock::time_point{
    std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>{1000.0 + seconds})};
}

///
///
auto clocked_context::run_until(const double seconds) -> std::size_t
{
  *now_ = at(seconds);
  return lua_.run_due(*now_);
}

} // namespace

SCENARIO("A task waits on the context's clock without holding anything up", "[script][tasks]")
{
  GIVEN("a context on a fake clock, with a task that waits twice")
  {
    auto clocked = clocked_context{};
    auto& lua = clocked.lua();
    lua.run(
      "steps = {} task = arude.tasks.spawn(function(a, b)"
      "  steps[#steps + 1] = a .. b arude.tasks.wait(2) steps[#steps + 1] = 'two'"
      "  arude.tasks.wait(0.5) steps[#steps + 1] = 'two and a half' end, 'x', 'y')",
      "spawn");

    THEN("it ran at once until its first wait, and is due when that ends")
    {
      REQUIRE(lua.evaluate("table.concat(steps, ',')") == "\"xy\"");
      REQUIRE(lua.evaluate("task.status") == "\"waiting\"");
      REQUIRE(lua.next_due() == clocked_context::at(2));
      REQUIRE(lua.evaluate("arude.time.now()") == "1000.0");
    }

    THEN("it carries on when the clock reaches each wait's end, and not before")
    {
      REQUIRE(clocked.run_until(1.9) == 0);
      REQUIRE(clocked.run_until(2) == 1);
      REQUIRE(lua.evaluate("table.concat(steps, ',')") == "\"xy,two\"");
      REQUIRE(clocked.run_until(3) == 1);
      REQUIRE(lua.evaluate("task.status") == "\"done\"");
      REQUIRE_FALSE(lua.next_due().has_value());
    }

    THEN("a cancelled task does not run again")
    {
      lua.run("task:cancel() task:cancel()", "cancel");
      REQUIRE(lua.evaluate("task.status") == "\"cancelled\"");
      REQUIRE(clocked.run_until(10) == 0);
      REQUIRE(lua.evaluate("#steps") == "1");
    }

    THEN("resuming its coroutine by hand leaves it waiting")
    {
      REQUIRE_NOTHROW(lua.run(
        "local co arude.tasks.spawn(function() co = coroutine.running() arude.tasks.wait(1) done = true end);"
        "coroutine.resume(co, 'not the token') assert(not done)",
        "misuse"));
      REQUIRE(clocked.run_until(1) == 1);
      REQUIRE(lua.evaluate("done") == "true");
    }
  }
}

SCENARIO("Tasks are refused what they cannot do", "[script][tasks]")
{
  GIVEN("a context")
  {
    auto clocked = clocked_context{};
    auto& lua = clocked.lua();

    THEN("waiting and awaiting outside a task, and misuse, raise errors that say so")
    {
      REQUIRE_NOTHROW(clocked.lua().run(
        "local ok, err = pcall(arude.tasks.wait, 1) assert(not ok and err:find('inside a task'));"
        "ok, err = pcall(arude.tasks.await, {}) assert(not ok and err:find('inside a task'));"
        "ok, err = pcall(arude.tasks.spawn, 5) assert(not ok and err:find('must be a function'));"
        "arude.tasks.spawn(function() ok, err = pcall(arude.tasks.await, {}) end);"
        "assert(not ok and err:find('takes an operation'));"
        "arude.tasks.spawn(function() ok, err = pcall(arude.tasks.wait, -1) end);"
        "assert(not ok and err:find('from zero'));"
        "local task = arude.tasks.spawn(function() end) assert(task.status == 'done');"
        "assert(not pcall(function() task.status = 'x' end));"
        "ok, err = pcall(task.cancel, {}) assert(not ok and err:find('not a task'))",
        "refused"));
    }

    THEN("a task that cancels itself stops at its next wait")
    {
      lua.run(
        "local task task = arude.tasks.spawn(function() arude.tasks.wait(0) task:cancel() arude.tasks.wait(1) "
        "after = true end) self_task = task",
        "self");
      REQUIRE(clocked.run_until(0) == 1);
      REQUIRE(lua.evaluate("self_task.status") == "\"cancelled\"");
      std::ignore = clocked.run_until(5);
      REQUIRE(lua.evaluate("after") == "nil");
    }
  }
}

SCENARIO("Timers call their function after a delay, or at an interval", "[script][tasks]")
{
  GIVEN("a context on a fake clock, with a timer of each kind")
  {
    auto clocked = clocked_context{};
    auto& lua = clocked.lua();
    lua.run(
      "calls = {} once = arude.timer.after(1, function() calls[#calls + 1] = 'once' end);"
      "ticker = arude.timer.every(0.5, function() calls[#calls + 1] = 'tick' end)",
      "timers");

    THEN("each runs when due, in the order due, and after() only once")
    {
      REQUIRE(clocked.run_until(0.5) == 1);
      REQUIRE(clocked.run_until(1) == 2);
      REQUIRE(lua.evaluate("table.concat(calls, ',')") == "\"tick,once,tick\"");
      REQUIRE(lua.evaluate("once.active") == "false");
      REQUIRE(lua.evaluate("ticker.active") == "true");
    }

    THEN("an interval timer that fell behind runs once, and goes on from then")
    {
      REQUIRE(clocked.run_until(10.2) == 2);
      REQUIRE(lua.next_due() == clocked_context::at(10.7));
    }

    THEN("a cancelled timer is not called again")
    {
      lua.run("ticker:cancel() once:cancel() ticker:cancel()", "cancel");
      REQUIRE(clocked.run_until(5) == 0);
      REQUIRE(lua.evaluate("#calls") == "0");
    }

    THEN("misuse raises errors that say so")
    {
      REQUIRE_NOTHROW(lua.run(
        "local ok, err = pcall(arude.timer.every, 0, print) assert(not ok and err:find('above zero'));"
        "ok, err = pcall(arude.timer.after, 1, 5) assert(not ok and err:find('calls a function'));"
        "ok, err = pcall(once.cancel, {}) assert(not ok and err:find('not a timer'));"
        "assert(not pcall(function() once.active = false end))",
        "misuse"));
    }
  }
}

SCENARIO("What is scheduled during a run waits for the next", "[script][tasks]")
{
  GIVEN("a timer that schedules another, due at once")
  {
    auto clocked = clocked_context{};
    auto& lua = clocked.lua();
    lua.run(
      "count = 0 arude.timer.after(0, function() arude.timer.after(0, function() count = count + 1 end) end)",
      "nested");

    THEN("each run takes one step")
    {
      REQUIRE(clocked.run_until(0) == 1);
      REQUIRE(lua.evaluate("count") == "0");
      REQUIRE(clocked.run_until(0) == 1);
      REQUIRE(lua.evaluate("count") == "1");
    }
  }
}

SCENARIO("A task or timer that fails is reported, and the rest still run", "[script][tasks]")
{
  GIVEN("a failing task, a failing timer, an endless timer, and a good one")
  {
    const auto records = test_helpers::log_recorder{};
    auto options = arude::script::context_options{};
    options.time_limit = std::chrono::milliseconds{50};
    auto clocked = clocked_context{options};
    auto& lua = clocked.lua();
    {
      const auto session = arude::log_session::start(test_helpers::callback_log_config());
      lua.run(
        "task = arude.tasks.spawn(function() arude.tasks.wait(1) error('task boom') end);"
        "arude.timer.after(1, function() error('timer boom') end);"
        "arude.timer.after(1, function() while true do end end);"
        "arude.timer.after(1, function() good = true end)",
        "failing");
      std::ignore = clocked.run_until(1);
    }

    THEN("each failure is logged with what failed, and the good timer ran")
    {
      REQUIRE(lua.evaluate("good") == "true");
      REQUIRE(lua.evaluate("task.status") == "\"failed\"");
      const auto failures = records.on("lua");
      REQUIRE(failures.size() >= 3);
      REQUIRE(failures[0].message.starts_with("A task failed: failing:1: task boom"));
      REQUIRE(failures[0].message.contains("stack traceback"));
      REQUIRE(failures[1].message.starts_with("A timer failed: failing:1: timer boom"));
      REQUIRE(failures.back().message == "A task or timer failed: script ran too long");
    }
  }
}

SCENARIO("The stubs declare tasks and timers", "[script][tasks]")
{
  GIVEN("a context")
  {
    auto lua = arude::script::context::create();
    const auto stubs = arude::script::generate_stubs(lua.bindings());

    THEN("their functions, and the classes they return, are there")
    {
      REQUIRE(stubs.contains("---@return arude.task\nfunction arude.tasks.spawn(fn, ...) end\n"));
      REQUIRE(stubs.contains("function arude.tasks.wait(seconds) end\n"));
      REQUIRE(stubs.contains("---@return arude.timer_handle\nfunction arude.timer.every(seconds, fn) end\n"));
      REQUIRE(stubs.contains("---@class arude.operation\n"));
    }
  }
}

SCENARIO("A task awaits work a bound function started", "[script][tasks]")
{
  GIVEN("a context with functions returning senders")
  {
    auto pool = arude::exec::context{1};
    auto lua = arude::script::context::create();
    arude::script::module(lua, "work")
      .function("answer", [] -> auto { return stdexec::just(42, std::string{"yes"}); })
      .doc("Answers, later.")
      .function(
        "broken", [] -> auto { return stdexec::just_error(std::make_exception_ptr(std::runtime_error{"broken"})); })
      .function("stopped", [] -> auto { return stdexec::just_stopped(); })
      .function(
        "doubled",
        [&pool](const int value) -> auto
        { return stdexec::schedule(pool.scheduler()) | stdexec::then([value] -> int { return value * 2; }); });

    THEN("await returns the values once the completion has reached the context's thread")
    {
      lua.run("arude.tasks.spawn(function() a, b = arude.tasks.await(work.answer()) end)", "await");
      REQUIRE(lua.evaluate("a") == "nil");
      REQUIRE(lua.run_pending() == 1);
      REQUIRE(lua.evaluate("a") == "42");
      REQUIRE(lua.evaluate("b") == "\"yes\"");
    }

    THEN("an operation that failed or was stopped raises its error in the task, which pcall catches")
    {
      lua.run(
        "arude.tasks.spawn(function() ok1, err1 = pcall(arude.tasks.await, work.broken()) end);"
        "arude.tasks.spawn(function() ok2, err2 = pcall(arude.tasks.await, work.stopped()) end)",
        "failures");
      REQUIRE(lua.run_pending() == 2);
      REQUIRE_NOTHROW(lua.run(
        "assert(not ok1 and err1:find('broken')) assert(not ok2 and err2 == 'the operation was stopped')", "check"));
    }

    THEN("an operation that has finished already returns at once")
    {
      lua.run("op = work.answer()", "start");
      std::ignore = lua.run_pending();
      REQUIRE_NOTHROW(lua.run(
        "assert(op.done) arude.tasks.spawn(function() late = arude.tasks.await(op) end) assert(late == 42)", "late"));
    }

    THEN("work on another thread completes on the context's")
    {
      lua.run("arude.tasks.spawn(function() result = arude.tasks.await(work.doubled(21)) end)", "pool");
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{5};
      while(lua.evaluate("result") == "nil" && std::chrono::steady_clock::now() < deadline)
      {
        std::ignore = lua.run_pending();
        std::this_thread::yield();
      }
      REQUIRE(lua.evaluate("result") == "42");
    }

    THEN("the stubs say the functions return operations")
    {
      REQUIRE(
        arude::script::generate_stubs(lua.bindings())
          .contains("---Answers, later.\n---@return arude.operation\nfunction work.answer() end\n"));
    }
  }
}

SCENARIO("A context going away waits for the work its functions started", "[script][tasks]")
{
  GIVEN("work running on another thread when the context goes")
  {
    auto pool = arude::exec::context{1};
    auto started = std::atomic<bool>{false};
    auto finished = std::atomic<bool>{false};
    const auto slow_work = [&started, &finished] -> void
    {
      started = true;
      std::this_thread::sleep_for(std::chrono::milliseconds{50});
      finished = true;
    };
    {
      auto lua = arude::script::context::create();
      arude::script::module(lua, "work")
        .function(
          "slow",
          [&pool, slow_work] -> auto { return stdexec::schedule(pool.scheduler()) | stdexec::then(slow_work); });
      lua.run("op = work.slow()", "slow");
      // Work that has not started when the context goes is stopped, and never
      // runs; this checks the context waits for what is running.
      while(!started)
      {
        std::this_thread::yield();
      }
    }

    THEN("the context waited for it to finish, and dropped its completion")
    {
      REQUIRE(finished);
    }
  }
}
