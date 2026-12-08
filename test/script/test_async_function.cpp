///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// module_builder::async_function(): operations a completion signal
/// finishes, awaited by tasks. Checks inside Lua are made with assert().
///

#include "arude/exception.hpp"
#include "arude/script/bind.hpp"
#include "arude/script/context.hpp"
#include "arude/script/generate_stubs.hpp"
#include "arude/sigslot/collector.hpp"
#include "arude/sigslot/sig.hpp"
#include "arude/sigslot/thread_policy.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace
{

///
/// What a stage reports while it moves and when it stops: its state and
/// where it is.
///
using status_sig_t =
  arude::sigslot::sig<void(std::string, double), arude::sigslot::discard, arude::sigslot::multi_thread>;

///
/// Why a stage cannot say where it is.
///
enum class stage_error : std::uint8_t
{
  not_homed
};

///
/// A stage that is told where to go, and announces when it got there.
///
class fake_stage final
{
public:
  ///
  /// Starts a move.
  /// \param position Where to, from zero.
  /// \throws arude::exception If position is below zero.
  ///
  auto start_move(double position) -> void;

  ///
  /// \return Where each move went, in order.
  ///
  [[nodiscard]] auto targets() const -> const std::vector<double>&;

  ///
  /// \return The signal its moves are announced on.
  ///
  [[nodiscard]] auto status() -> status_sig_t&;

private:
  std::vector<double> targets_;
  status_sig_t status_;
};

///
///
auto fake_stage::start_move(const double position) -> void
{
  if(position < 0.0)
  {
    throw arude::exception{"the position is out of range"};
  }
  targets_.push_back(position);
}

///
///
auto fake_stage::targets() const -> const std::vector<double>&
{
  return targets_;
}

///
///
auto fake_stage::status() -> status_sig_t&
{
  return status_;
}

///
/// Finishes a move when the stage stops, passing over its progress reports,
/// and fails it when the stage jams.
/// \param state What the stage reports.
/// \param where Where it is.
/// \return Where it stopped, or nothing while it still moves.
/// \throws arude::exception If the stage jammed.
///
auto stopped_at(const std::string& state, const double where) -> std::optional<double>
{
  if(state == "jammed")
  {
    throw arude::exception{"the stage jammed"};
  }
  if(state != "stopped")
  {
    return std::nullopt;
  }
  return where;
}

} // namespace

SCENARIO("A task awaits an operation a completion signal finishes", "[script][tasks]")
{
  GIVEN("a stage bound with async functions")
  {
    auto stage = fake_stage{};
    auto lua = arude::script::context::create();
    arude::script::module(lua, "stage", stage)
      .async_function("move_to", &fake_stage::start_move, stage.status(), stopped_at)
      .doc("Moves the stage.")
      .params("position")
      .async_function(
        "home",
        [] -> void {},
        stage.status(),
        [](const std::string& state, [[maybe_unused]] const double where) -> bool { return state == "homed"; })
      .async_function(
        "locate",
        [] -> void {},
        stage.status(),
        [](const std::string& state, const double where) -> std::optional<std::expected<double, stage_error>>
        {
          if(state == "lost")
          {
            return std::unexpected{stage_error::not_homed};
          }
          if(state == "found")
          {
            return where;
          }
          return std::nullopt;
        });

    THEN("the call starts the move, and the end it announces finishes the operation on the context's thread")
    {
      lua.run("arude.tasks.spawn(function() reached = arude.tasks.await(stage.move_to(10)) end)", "move");
      REQUIRE(stage.targets() == std::vector<double>{10.0});
      stage.status()("moving", 4.0);
      REQUIRE(lua.run_pending() == 0);
      stage.status()("stopped", 9.5);
      REQUIRE(lua.evaluate("reached") == "nil");
      REQUIRE(lua.run_pending() == 1);
      REQUIRE(lua.evaluate("reached") == "9.5");
    }

    THEN("the connection ends with the operation")
    {
      lua.run("op = stage.move_to(1)", "move");
      REQUIRE(stage.status().size() == 1);
      stage.status()("stopped", 1.0);
      REQUIRE(stage.status().size() == 0);
      std::ignore = lua.run_pending();
      REQUIRE(lua.evaluate("op.done") == "true");
    }

    THEN("a trigger that throws raises the error in the script, and nothing waits")
    {
      REQUIRE_NOTHROW(
        lua.run("local ok, err = pcall(stage.move_to, -1) assert(not ok and err:find('out of range'))", "refused"));
      REQUIRE(stage.status().size() == 0);
    }

    THEN("a handler that throws fails the operation")
    {
      lua.run("arude.tasks.spawn(function() ok, err = pcall(arude.tasks.await, stage.move_to(3)) end)", "jam");
      stage.status()("jammed", 2.0);
      REQUIRE(lua.run_pending() == 1);
      REQUIRE_NOTHROW(lua.run("assert(not ok and err:find('the stage jammed'))", "check"));
    }

    THEN("a handler giving bool finishes with no results, and every call waiting then")
    {
      lua.run(
        "for i = 1, 2 do arude.tasks.spawn(function() local results = select('#', arude.tasks.await(stage.home()));"
        "homed = (homed or 0) + results + 1 end) end",
        "home");
      stage.status()("stopped", 0.0);
      REQUIRE(lua.run_pending() == 0);
      stage.status()("homed", 0.0);
      REQUIRE(lua.run_pending() == 2);
      REQUIRE(lua.evaluate("homed") == "2");
    }

    THEN("a std::expected finishes the operation with its value, or fails it with its error")
    {
      lua.run("arude.tasks.spawn(function() ok, err = pcall(arude.tasks.await, stage.locate()) end)", "lost");
      stage.status()("lost", 0.0);
      std::ignore = lua.run_pending();
      lua.run("arude.tasks.spawn(function() found = arude.tasks.await(stage.locate()) end)", "found");
      stage.status()("found", 7.0);
      std::ignore = lua.run_pending();
      REQUIRE_NOTHROW(lua.run("assert(not ok and err == 'not homed') assert(found == 7)", "check"));
    }

    THEN("an end announced on another thread finishes the operation on the context's")
    {
      lua.run("arude.tasks.spawn(function() reached = arude.tasks.await(stage.move_to(5)) end)", "move");
      std::thread{[&stage] -> void { stage.status()("stopped", 5.0); }}.join();
      REQUIRE(lua.run_pending() == 1);
      REQUIRE(lua.evaluate("reached") == "5.0");
    }

    THEN("many calls leave no connections behind")
    {
      for(auto i = 0; i < 200; ++i)
      {
        lua.run("stage.move_to(1)", "move");
        stage.status()("stopped", 1.0);
      }
      REQUIRE(lua.run_pending() == 200);
      REQUIRE(stage.status().size() == 0);
    }

    THEN("the stubs say the functions return operations")
    {
      REQUIRE(
        arude::script::generate_stubs(lua.bindings())
          .contains(
            "---Moves the stage.\n---@param position number\n---@return arude.operation\n"
            "function stage.move_to(position) end\n"));
    }
  }
}

SCENARIO("An async function sees an end its trigger announces at once", "[script][tasks]")
{
  GIVEN("a trigger that emits the completion itself")
  {
    auto status = status_sig_t{};
    auto lua = arude::script::context::create();
    arude::script::module(lua, "stage")
      .async_function("stay", [&status] -> void { status("stopped", 0.0); }, status, stopped_at);

    THEN("the operation finishes")
    {
      lua.run("op = stage.stay()", "stay");
      REQUIRE(lua.run_pending() == 1);
      REQUIRE(lua.evaluate("op.done") == "true");
    }
  }
}

SCENARIO("A context going away releases what its async functions wait on", "[script][tasks]")
{
  GIVEN("an operation still waiting when the context goes")
  {
    auto status = status_sig_t{};
    {
      auto lua = arude::script::context::create();
      arude::script::module(lua, "stage").async_function("move_to", [](const double) -> void {}, status, stopped_at);
      lua.run("op = stage.move_to(1)", "move");
      REQUIRE(status.size() == 1);
    }

    THEN("its connection is gone, and a later end reaches nothing")
    {
      REQUIRE(status.size() == 0);
      REQUIRE_NOTHROW(status("stopped", 1.0));
    }
  }
}
