///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// addon_manager: loading in order, environments, ticks, reloading,
/// unloading, what happens when an addon fails, and the files and
/// permissions each addon gets.
///

#include "arude/log.hpp"
#include "arude/script/addon/addon_locations.hpp"
#include "arude/script/addon/addon_manager.hpp"
#include "arude/script/bind.hpp"
#include "arude/script/context.hpp"
#include "arude/script/context_options.hpp"
#include "arude/script/folder_backend.hpp"
#include "arude/script/script_error.hpp"
#include "arude/script/vfs.hpp"
#include "arude/sigslot/sig.hpp"
#include "test/helpers/log_recorder.hpp"
#include "test/helpers/temp_directory.hpp"
#include "test/helpers/write_text.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace
{

using namespace std::chrono_literals;

///
/// A host with a folder of addons: a context on a clock the test moves, a
/// module host with note(), which records what addons say, and a signal they
/// connect to, and a log session catching what fails.
///
class addon_host final
{
public: // Structors / Operators
  ///
  /// Ctor.
  /// \param name The name of the addons' folder.
  ///
  explicit addon_host(const std::string_view name)
    : folder_{name}
  {
    arude::script::module(lua_, "host")
      .function("note", [this](const std::string& text) -> void { notes_.push_back(text); })
      .signal("changed", changed_);
  }

public: // Accessors
  ///
  /// \return The context.
  ///
  [[nodiscard]] auto lua() -> arude::script::context& { return lua_; }

  ///
  /// \return The time on the context's clock.
  ///
  [[nodiscard]] auto time() const -> std::chrono::steady_clock::time_point { return time_; }

  ///
  /// \return What addons said through host.note(), which is then forgotten.
  ///
  [[nodiscard]] auto take_notes() -> std::vector<std::string> { return std::exchange(notes_, {}); }

  ///
  /// Ends the log session, which flushes it, and starts another.
  /// \return What failed, as logged so far.
  ///
  [[nodiscard]] auto failures() -> std::vector<std::string>;

public: // Methods
  ///
  /// Writes a file of an addon.
  /// \param id The addon.
  /// \param file The file, within its folder.
  /// \param text What it holds.
  ///
  auto put(std::string_view id, std::string_view file, std::string_view text) -> void;

  ///
  /// Writes an addon: its manifest and its entry file.
  /// \param id Its id.
  /// \param main What its entry file holds.
  /// \param manifest More lines of its manifest.
  ///
  auto put_addon(std::string_view id, std::string_view main, std::string_view manifest = {}) -> void;

  ///
  /// \return The addons in the folder.
  ///
  [[nodiscard]] auto discover() const -> std::vector<arude::script::discovered_addon>;

  ///
  /// Moves the clock on.
  /// \param by How far.
  ///
  auto advance(std::chrono::steady_clock::duration by) -> void { time_ += by; }

  ///
  /// Emits the signal addons connect to.
  /// \param value What to emit.
  ///
  auto emit(const int value) -> void { changed_(value); }

private: // Variables
  test_helpers::temp_directory folder_;
  std::chrono::steady_clock::time_point time_ = std::chrono::steady_clock::time_point{} + 1h;
  test_helpers::log_recorder records_;
  std::optional<arude::log_session> session_{arude::log_session::start(test_helpers::callback_log_config())};
  // What the context's bindings reach, so declared before it, to outlive it.
  std::vector<std::string> notes_;
  arude::sigslot::sig<void(int)> changed_;
  arude::script::context lua_ = arude::script::context::create(
    arude::script::context_options{
      .time_limit = 50ms, .clock = [this] -> std::chrono::steady_clock::time_point { return time_; }});
};

///
///
auto addon_host::failures() -> std::vector<std::string>
{
  session_.reset();
  session_.emplace(arude::log_session::start(test_helpers::callback_log_config()));
  auto messages = std::vector<std::string>{};
  for(const auto& record : records_.on("lua"))
  {
    messages.push_back(record.message);
  }
  return messages;
}

///
///
auto addon_host::put(const std::string_view id, const std::string_view file, const std::string_view text) -> void
{
  const auto path = folder_.path() / id / file;
  std::filesystem::create_directories(path.parent_path());
  test_helpers::write_text(path, text);
}

///
///
auto addon_host::put_addon(const std::string_view id, const std::string_view main, const std::string_view manifest)
  -> void
{
  put(
    id,
    "addon.toml",
    std::format(
      "[addon]\nversion = 1\nid = \"{}\"\nname = \"Addon {}\"\naddon_version = \"1.2.3\"\napi = 1\n{}\n",
      id,
      id,
      manifest));
  put(id, "main.lua", main);
}

///
///
auto addon_host::discover() const -> std::vector<arude::script::discovered_addon>
{
  const auto locations = std::vector{
    arude::script::addon_location{
                                  .origin = arude::script::addon_origin::bundled,
                                  .files = std::make_shared<const arude::script::folder_backend>(folder_.path())}
  };
  auto found = arude::script::discover_addons(locations, arude::script::application_info{});
  REQUIRE(found.problems.empty());
  return std::move(found.addons);
}

// Connects to host.sigs.changed and starts a timer in init, and shares a
// function through its exports.
inline constexpr auto alpha_main =
  std::string_view{"local id, ns = ...\n"
                   "local M = { exports = { greet = function() return 'hello from ' .. id end } }\n"
                   "function M.init()\n"
                   "  host.note('alpha init')\n"
                   "  host.sigs.changed:connect(function(value) host.note('alpha heard ' .. value) end)\n"
                   "  arude.timer.every(1, function() host.note('alpha timer') end)\n"
                   "end\n"
                   "function M.shutdown() host.note('alpha shutdown') end\n"
                   "return M\n"};

// Depends on alpha, uses its exports, requires a file of its own that shares
// ns, and ticks.
inline constexpr auto beta_main =
  std::string_view{"local id, ns = ...\n"
                   "ns.greeting = arude.addons.get('alpha').exports.greet()\n"
                   "local helper = require('helper')\n"
                   "local M = { tick_rate = 10 }\n"
                   "function M.init()\n"
                   "  host.note('beta init: ' .. helper.describe())\n"
                   "  host.sigs.changed:connect(function(value) host.note('beta heard ' .. value) end)\n"
                   "end\n"
                   "function M.tick(dt) host.note(string.format('beta tick %.2f', dt)) end\n"
                   "function M.shutdown() host.note('beta shutdown') end\n"
                   "return M\n"};

inline constexpr auto beta_helper =
  std::string_view{"local name, ns = ...\n"
                   "return { describe = function() return name .. ' says ' .. ns.greeting end }\n"};

} // namespace

SCENARIO("Two addons load, one reloads, and nothing it registered survives", "[script][addons]")
{
  GIVEN("alpha, and beta depending on it")
  {
    auto host = addon_host{"addons_lifecycle"};
    host.put_addon("beta", beta_main, "dependencies = [\"alpha\"]");
    host.put("beta", "helper.lua", beta_helper);
    host.put_addon("alpha", alpha_main);
    // Before the manager, which announces the shutdowns as it is destroyed.
    auto changes = std::vector<std::pair<std::string, arude::script::addon_state>>{};
    auto manager = arude::script::addon_manager{host.lua()};
    const auto connection = manager.sigs().state_changed.connect(
      [&changes](const std::string& id, const arude::script::addon_state state) -> void
      { changes.emplace_back(id, state); });
    manager.start(host.discover());

    THEN("they load in order, each through its entry file and init, and each change is announced")
    {
      REQUIRE(manager.ids() == std::vector<std::string>{"alpha", "beta"});
      REQUIRE(manager.state("alpha") == arude::script::addon_state::initialised);
      REQUIRE(manager.state("beta") == arude::script::addon_state::initialised);
      REQUIRE(host.take_notes() == std::vector<std::string>{"alpha init", "beta init: helper says hello from alpha"});
      REQUIRE(
        changes == std::vector<std::pair<std::string, arude::script::addon_state>>{
                     {"alpha",    arude::script::addon_state::resolved},
                     { "beta",    arude::script::addon_state::resolved},
                     {"alpha", arude::script::addon_state::initialised},
                     { "beta", arude::script::addon_state::initialised},
      });
      host.emit(1);
      REQUIRE(host.take_notes() == std::vector<std::string>{"alpha heard 1", "beta heard 1"});
    }

    WHEN("beta is reloaded after its files changed")
    {
      host.put("beta", "helper.lua", "local name, ns = ... return { describe = function() return 'changed' end }");
      std::ignore = host.take_notes();
      REQUIRE(manager.reload("beta"));

      THEN("it is shut down and loaded from its files again, and its old connection is gone")
      {
        REQUIRE(host.take_notes() == std::vector<std::string>{"beta shutdown", "beta init: changed"});
        host.emit(2);
        REQUIRE(host.take_notes() == std::vector<std::string>{"alpha heard 2", "beta heard 2"});
      }
    }

    WHEN("alpha is reloaded")
    {
      std::ignore = host.take_notes();
      REQUIRE(manager.reload("alpha"));

      THEN("beta, depending on it, goes down first and comes back after it")
      {
        REQUIRE(
          host.take_notes() == std::vector<std::string>{
                                 "beta shutdown",
                                 "alpha shutdown",
                                 "alpha init",
                                 "beta init: helper says hello from alpha",
                               });
        host.emit(3);
        REQUIRE(host.take_notes() == std::vector<std::string>{"alpha heard 3", "beta heard 3"});
        std::ignore = host.lua().run_due(host.time() + 1s);
        REQUIRE(host.take_notes() == std::vector<std::string>{"alpha timer"});
      }
    }

    WHEN("alpha is unloaded")
    {
      std::ignore = host.take_notes();
      manager.unload("alpha");

      THEN("beta goes first, and neither connections, timers nor ticks are left")
      {
        REQUIRE(host.take_notes() == std::vector<std::string>{"beta shutdown", "alpha shutdown"});
        REQUIRE(manager.state("alpha") == arude::script::addon_state::shut_down);
        REQUIRE(manager.state("beta") == arude::script::addon_state::shut_down);
        host.emit(4);
        std::ignore = host.lua().run_due(host.time() + 5s);
        REQUIRE(manager.run_due(host.time() + 5s) == 0);
        REQUIRE_FALSE(manager.next_due().has_value());
        REQUIRE(host.take_notes().empty());
        REQUIRE(host.lua().evaluate("arude.addons.get('alpha')") == "nil");
      }

      THEN("unloading again does nothing, and loading beta loads alpha first")
      {
        std::ignore = host.take_notes();
        manager.unload("beta");
        REQUIRE(host.take_notes().empty());
        REQUIRE(manager.load("beta"));
        REQUIRE(host.take_notes() == std::vector<std::string>{"alpha init", "beta init: helper says hello from alpha"});
      }
    }

    WHEN("the manager is destroyed")
    {
      std::ignore = host.take_notes();
      {
        const auto doomed = std::move(manager);
      }

      THEN("every addon is shut down in reverse load order, and another manager may take the context")
      {
        REQUIRE(host.take_notes() == std::vector<std::string>{"beta shutdown", "alpha shutdown"});
        manager = arude::script::addon_manager{host.lua()};
        REQUIRE(manager.ids().empty());
      }
    }
  }
}

SCENARIO("Addons tick at their own rates", "[script][addons]")
{
  GIVEN("beta ticking at 10 Hz, and gamma changing its rate as it ticks")
  {
    auto host = addon_host{"addons_ticks"};
    host.put_addon("alpha", alpha_main);
    host.put_addon("beta", beta_main, "dependencies = [\"alpha\"]");
    host.put("beta", "helper.lua", beta_helper);
    host.put_addon(
      "gamma",
      "local M = {}\n"
      "function M.tick(dt) host.note('gamma tick') addon:tick_rate(addon:tick_rate() / 2) end\n"
      "return M\n");
    auto manager = arude::script::addon_manager{host.lua()};
    manager.start(host.discover());
    const auto start = host.time();
    std::ignore = host.take_notes();

    THEN("an addon without a rate ticks at 60 Hz, and the next tick is the earliest due")
    {
      REQUIRE(manager.tick_rate("gamma") == arude::script::addon_manager::default_tick_rate);
      REQUIRE(manager.tick_rate("beta") == 10.0);
      REQUIRE(manager.tick_rate("alpha") == arude::script::addon_manager::default_tick_rate);
      REQUIRE(manager.next_due() > start);
      REQUIRE(manager.next_due() <= start + 17ms);
    }

    THEN("each ticks when due, given the time since its previous tick, and once only when behind")
    {
      REQUIRE(manager.run_due(start + 50ms) == 1);
      REQUIRE(host.take_notes() == std::vector<std::string>{"gamma tick"});
      REQUIRE(manager.tick_rate("gamma") == 30.0);
      REQUIRE(manager.run_due(start + 100ms) == 2);
      REQUIRE(host.take_notes() == std::vector<std::string>{"beta tick 0.10", "gamma tick"});
      REQUIRE(manager.run_due(start + 1s) == 2);
      REQUIRE(host.take_notes() == std::vector<std::string>{"beta tick 0.90", "gamma tick"});
      REQUIRE(manager.run_due(start + 1s) == 0);
    }
  }
}

SCENARIO("Each addon has an environment of its own", "[script][addons]")
{
  GIVEN("two addons writing globals of the same name")
  {
    auto host = addon_host{"addons_environments"};
    host.put_addon(
      "one",
      "shared = 'one'\n"
      "host.note(addon.id .. ' ' .. addon.name .. ' ' .. addon.version)\n"
      "host.note(load('return shared')())\n"
      "local ok, err = pcall(function() addon.id = 'other' end)\n"
      "host.note(tostring(ok))\n"
      "local ok_rate = pcall(function() addon:tick_rate(1001) end)\n"
      "host.note(tostring(ok_rate))\n");
    host.put_addon("two", "host.note(tostring(shared)) shared = 'two'");
    auto manager = arude::script::addon_manager{host.lua()};
    manager.start(host.discover());

    THEN("neither sees the other's, nor does the host, and the handle is read-only")
    {
      REQUIRE(host.take_notes() == std::vector<std::string>{"one Addon one 1.2.3", "one", "false", "false", "nil"});
      REQUIRE(host.lua().evaluate("shared") == "nil");
      REQUIRE(host.lua().evaluate("addon") == "nil");
    }
  }
}

SCENARIO("An addon that fails is marked failed, and so is what depends on it", "[script][addons]")
{
  GIVEN("addons failing in each way, and one depending on a failing one")
  {
    auto host = addon_host{"addons_failing"};
    host.put_addon("entry_error", "error('entry boom')");
    host.put_addon("dependent", "", "dependencies = [\"entry_error\"]");
    host.put_addon("not_a_table", "return 42");
    host.put_addon("bad_rate", "return { tick_rate = 2000 }");
    host.put_addon("bad_tick", "return { tick = 'often' }");
    host.put_addon("bad_init", "return { init = true }");
    host.put_addon(
      "init_error",
      "return { init = function() host.sigs.changed:connect(function() host.note('still here') end) error('init boom') "
      "end, shutdown = function() host.note('init_error shutdown') end }");
    host.put_addon("endless", "return { init = function() while true do end end }");
    host.put_addon("missing_dependency", "", "dependencies = [\"nowhere >=1.0\"]");
    host.put_addon("shutdown_error", "return { shutdown = function() error('shutdown boom') end }");
    host.put_addon(
      "ticking",
      "return { tick = function() error('tick boom') end, shutdown = function() host.note('ticking shutdown') end }");
    host.put_addon(
      "on_ticking",
      "return { shutdown = function() host.note('on_ticking shutdown') end }",
      "dependencies = [\"ticking\"]");
    auto manager = arude::script::addon_manager{host.lua()};
    manager.start(host.discover());

    THEN("each says why")
    {
      REQUIRE(manager.failure("entry_error").contains("addon:/main.lua:1: entry boom"));
      REQUIRE(manager.failure("dependent") == "it needs entry_error, which failed");
      REQUIRE(manager.failure("not_a_table") == "its entry file returned a number, not a table");
      REQUIRE(manager.failure("bad_rate") == "its tick_rate is 2000, not a rate from 1 to 1000 Hz");
      REQUIRE(manager.failure("bad_tick") == "its tick is a string, not a function");
      REQUIRE(manager.failure("bad_init") == "its init is a boolean, not a function");
      REQUIRE(manager.failure("init_error").contains("init boom"));
      REQUIRE(manager.failure("endless") == "script ran too long");
      REQUIRE(manager.failure("missing_dependency") == "it needs nowhere >=1.0.0, which is missing");
      REQUIRE(manager.ids().back() == "missing_dependency");
      REQUIRE(manager.state("shutdown_error") == arude::script::addon_state::initialised);
      REQUIRE(manager.failure("shutdown_error").empty());
      REQUIRE_FALSE(manager.state("nowhere").has_value());
    }

    THEN("an addon whose init failed is not shut down, and what it registered is released")
    {
      host.emit(1);
      REQUIRE(host.take_notes().empty());
      REQUIRE_FALSE(manager.load("missing_dependency"));
      REQUIRE_FALSE(manager.reload("missing_dependency"));
    }

    THEN("a failing shutdown is logged, and the addon is shut down all the same")
    {
      manager.unload("shutdown_error");
      REQUIRE(manager.state("shutdown_error") == arude::script::addon_state::shut_down);
      REQUIRE(host.failures().back().contains("shutdown boom"));
    }

    THEN("an addon whose tick keeps failing is shut down, and what depends on it too")
    {
      std::ignore = host.take_notes();
      for(auto tick = std::size_t{0}; tick < arude::script::addon_manager::tick_failure_limit; ++tick)
      {
        host.advance(1s);
        REQUIRE(manager.state("ticking") == arude::script::addon_state::initialised);
        std::ignore = manager.run_due(host.time());
      }
      REQUIRE(manager.state("ticking") == arude::script::addon_state::failed);
      REQUIRE(manager.failure("ticking").starts_with("its tick failed 10 times in a row, the last time with: "));
      REQUIRE(manager.failure("on_ticking") == "it needs ticking, which failed");
      REQUIRE(host.take_notes() == std::vector<std::string>{"on_ticking shutdown", "ticking shutdown"});
      REQUIRE(host.failures().back().contains("tick boom"));
    }
  }
}

SCENARIO("Addons loaded on demand wait to be asked for", "[script][addons]")
{
  GIVEN("an addon loaded on demand, depending on one that is not")
  {
    auto host = addon_host{"addons_on_demand"};
    host.put_addon("alpha", alpha_main);
    host.put_addon(
      "later",
      "return { init = function() host.note('later init') end }",
      "load_on_demand = true\ndependencies = [\"alpha\"]");
    auto manager = arude::script::addon_manager{host.lua()};
    manager.start(host.discover());

    THEN("it waits until it is loaded")
    {
      REQUIRE(manager.state("later") == arude::script::addon_state::resolved);
      REQUIRE(host.take_notes() == std::vector<std::string>{"alpha init"});
      REQUIRE(manager.load("later"));
      REQUIRE(manager.load("later"));
      REQUIRE(host.take_notes() == std::vector<std::string>{"later init"});
    }

    THEN("what the manager does not have, and starting twice, are refused")
    {
      auto error = std::optional<arude::script::script_error>{};
      try
      {
        std::ignore = manager.load("unknown");
      }
      catch(const arude::script::exception_t& e)
      {
        error = e.data();
      }
      REQUIRE(error == arude::script::script_error::not_found);
      REQUIRE_THROWS_AS(manager.unload("unknown"), arude::script::exception_t);
      REQUIRE_THROWS_AS(manager.reload("unknown"), arude::script::exception_t);
      REQUIRE_THROWS_AS(std::ignore = manager.tick_rate("unknown"), arude::script::exception_t);
      REQUIRE(manager.failure("unknown").empty());
      REQUIRE_THROWS_AS(manager.start({}), arude::script::exception_t);
      REQUIRE_THROWS_AS(arude::script::addon_manager{host.lua()}, arude::script::exception_t);
    }
  }
}

namespace
{

// Counts its runs in saved variables, and leaves things in them at shutdown
// that cannot be saved.
inline constexpr auto keeper_main = std::string_view{
  "local M = {}\n"
  "function M.init()\n"
  "  KeeperDB = KeeperDB or { runs = 0, names = {} }\n"
  "  KeeperDB.runs = KeeperDB.runs + 1\n"
  "  Counter = (Counter or 0) + 0.5\n"
  "  host.note(string.format('runs %d counter %.1f names %d', KeeperDB.runs, Counter, #KeeperDB.names))\n"
  "end\n"
  "function M.shutdown()\n"
  "  KeeperDB.names[#KeeperDB.names + 1] = 'run ' .. KeeperDB.runs\n"
  "  KeeperDB.skipped = function() end\n"
  "  KeeperDB.mixed = { 1, 2, x = 3 }\n"
  "  KeeperDB.bytes = '\\255'\n"
  "  local deep = {}\n"
  "  KeeperDB.deep = deep\n"
  "  for _ = 1, 20 do local next = {} deep.next = next deep = next end\n"
  "end\n"
  "return M\n"};

// Includes string, a global the addon never sets, which must not be read
// through its environment and saved.
inline constexpr auto keeper_manifest =
  std::string_view{R"(saved_variables = ["KeeperDB", "Counter", "Unset", "string"])"};

///
/// \param messages Messages.
/// \param part What one of them should hold.
/// \return Whether one does.
///
auto any_contains(const std::vector<std::string>& messages, const std::string_view part) -> bool
{
  return std::ranges::any_of(messages, [part](const std::string& message) -> bool { return message.contains(part); });
}

} // namespace

SCENARIO("Saved variables are kept between runs, as data", "[script][addons]")
{
  GIVEN("an addon counting its runs in saved variables, and a folder to keep them in")
  {
    auto host = addon_host{"addons_saved"};
    const auto folder = test_helpers::temp_directory{"addons_saved_variables"};
    host.put_addon("keeper", keeper_main, keeper_manifest);
    const auto options = arude::script::addon_manager_options{.saved_variables = folder.path() / "saved"};
    auto manager = std::optional<arude::script::addon_manager>{std::in_place, host.lua(), options};
    manager->start(host.discover());

    THEN("they survive a reload, and a new manager reads them from the file")
    {
      REQUIRE(manager->reload("keeper"));
      manager.reset();
      REQUIRE(std::filesystem::exists(folder.path() / "saved" / "keeper.toml"));
      manager.emplace(host.lua(), options);
      manager->start(host.discover());
      REQUIRE(
        host.take_notes() == std::vector<std::string>{
                               "runs 1 counter 0.5 names 0",
                               "runs 2 counter 1.0 names 1",
                               "runs 3 counter 1.5 names 2",
                             });
    }

    THEN("what cannot be saved is left out, and logged")
    {
      manager->unload("keeper");
      const auto failures = host.failures();
      REQUIRE(any_contains(failures, "KeeperDB.skipped: a function cannot be saved"));
      REQUIRE(any_contains(failures, "KeeperDB.mixed: a table with keys other than strings"));
      REQUIRE(any_contains(failures, "KeeperDB.bytes: a string that is not UTF-8 cannot be saved"));
      REQUIRE(any_contains(failures, "tables nested more than 16 deep cannot be saved"));
      REQUIRE_FALSE(any_contains(failures, "Unset"));
    }
  }

  GIVEN("an addon with saved variables, and no folder to keep them in")
  {
    auto host = addon_host{"addons_saved_in_memory"};
    host.put_addon("keeper", keeper_main, keeper_manifest);
    auto manager = std::optional<arude::script::addon_manager>{std::in_place, host.lua()};
    manager->start(host.discover());

    THEN("they survive a reload, but not the manager")
    {
      REQUIRE(manager->reload("keeper"));
      manager.reset();
      manager.emplace(host.lua());
      manager->start(host.discover());
      REQUIRE(
        host.take_notes() == std::vector<std::string>{
                               "runs 1 counter 0.5 names 0",
                               "runs 2 counter 1.0 names 1",
                               "runs 1 counter 0.5 names 0",
                             });
    }
  }

  GIVEN("a file of saved variables that does not parse")
  {
    auto host = addon_host{"addons_saved_broken"};
    const auto folder = test_helpers::temp_directory{"addons_saved_broken_variables"};
    host.put_addon("keeper", keeper_main, keeper_manifest);
    test_helpers::write_text(folder.path() / "keeper.toml", "not = [toml");
    auto manager =
      arude::script::addon_manager{host.lua(), arude::script::addon_manager_options{.saved_variables = folder.path()}};
    manager.start(host.discover());

    THEN("the addon starts afresh, and the file is logged")
    {
      REQUIRE(host.take_notes() == std::vector<std::string>{"runs 1 counter 0.5 names 0"});
      REQUIRE(any_contains(host.failures(), "Reading the saved variables of addon keeper"));
    }
  }
}

namespace
{

// Notes which mounts its arude.vfs reaches, writes to data:, and checks that
// the shared arude is out of reach.
inline constexpr auto mounts_main = std::string_view{R"(
local id = ...
local M = {}
function M.init()
  for _, mount in ipairs({ "addon", "data", "cache", "music" }) do
    if pcall(arude.vfs.list, mount .. ":/") then
      host.note(id .. " " .. mount)
    end
  end
  assert(_G == _ENV and _G.arude == arude)
  assert(arude.log and arude.timer, "arude reads through to the shared one")
  assert(not pcall(function() arude.vfs = nil end))
  assert(not pcall(function() arude.extra = 1 end))
  if pcall(arude.vfs.list, "data:/") then
    assert(arude.vfs.write("data:/note.txt", id))
    local _, problem = arude.vfs.write("data:/big.txt", string.rep("x", 64))
    host.note(id .. " " .. problem.code)
    host.note(id .. " reads " .. files.read("data:/note.txt"))
  end
  host.note(id .. " " .. (pcall(files.read, "music:/song.txt") and "reads music" or "cannot read music"))
end
return M
)"};

} // namespace

SCENARIO("Each addon reaches its own files, and the mounts it is granted", "[script][addons][vfs]")
{
  GIVEN("a trusted addon, two that are not, a host mount, and a grant hook")
  {
    auto host = addon_host{"addons_mounts"};
    const auto folder = test_helpers::temp_directory{"addons_mounts_data"};
    test_helpers::write_text(folder.path() / "song.txt", "la");
    host.lua().file_system().mount("music", std::make_shared<arude::script::folder_backend>(folder.path()));
    host.put_addon("alpha", mounts_main, R"(permissions = ["vfs.data", "vfs.cache", "vfs.music"])");
    host.put_addon("beta", mounts_main, R"(permissions = ["vfs.data", "vfs.music", "qml.trusted"])");
    host.put_addon("gamma", mounts_main);
    auto addons = host.discover();
    std::ranges::find_if(
      addons, [](const arude::script::discovered_addon& addon) -> bool { return addon.manifest.id == "alpha"; })
      ->trusted = true;

    // A host function given a path, which it reads through the files of the
    // code calling it.
    arude::script::module(host.lua(), "files")
      .function(
        "read",
        [&host](const std::string& path) -> std::string
        { return host.lua().calling_file_system()->read(path).value_or("missing"); })
      .path_param(1, arude::script::access::read);

    auto asked = std::vector<std::string>{};
    auto manager = arude::script::addon_manager{
      host.lua(),
      arude::script::addon_manager_options{
                                           .data = folder.path() / "data",
                                           .cache = folder.path() / "cache",
                                           .data_quota = 32,
                                           .grant = [&asked](const arude::script::discovered_addon& addon, const std::string_view permission) -> bool
        {
          asked.push_back(std::format("{} {}", addon.manifest.id, permission));
          return permission == "vfs.data";
        }, }
    };
    manager.start(std::move(addons));

    THEN("each reaches its own files and what it was granted, and only the untrusted are asked about")
    {
      REQUIRE(manager.state("alpha") == arude::script::addon_state::initialised);
      REQUIRE(manager.state("gamma") == arude::script::addon_state::initialised);
      REQUIRE(
        host.take_notes() == std::vector<std::string>{
                               "alpha addon",
                               "alpha data",
                               "alpha cache",
                               "alpha music",
                               "alpha over_quota",
                               "alpha reads alpha",
                               "alpha reads music",
                               "beta addon",
                               "beta data",
                               "beta over_quota",
                               "beta reads beta",
                               "beta cannot read music",
                               "gamma addon",
                               "gamma cannot read music",
                             });
      REQUIRE(asked == std::vector<std::string>{"beta vfs.data", "beta vfs.music", "beta qml.trusted"});
      REQUIRE(manager.permissions("alpha") == std::vector<std::string>{"vfs.data", "vfs.cache", "vfs.music"});
      REQUIRE(manager.permissions("beta") == std::vector<std::string>{"vfs.data"});
      REQUIRE(manager.permissions("gamma").empty());
      REQUIRE(manager.permissions("nobody").empty());
    }

    THEN("each writes to a folder of its own")
    {
      const auto data = arude::script::folder_backend{folder.path() / "data"};
      REQUIRE(data.read("alpha/note.txt").value() == "alpha");
      REQUIRE(data.read("beta/note.txt").value() == "beta");
      REQUIRE_FALSE(std::filesystem::exists(folder.path() / "data" / "gamma"));
    }

    THEN("a reload keeps what was granted, without asking again")
    {
      asked.clear();
      REQUIRE(manager.reload("beta"));
      REQUIRE(asked.empty());
      REQUIRE(manager.permissions("beta") == std::vector<std::string>{"vfs.data"});
    }

    THEN("host scripts still reach every mount the host made, and so do host functions they call")
    {
      REQUIRE(host.lua().evaluate("arude.vfs.read('music:/song.txt')") == R"("la")");
      REQUIRE(host.lua().evaluate("files.read('music:/song.txt')") == R"("la")");
      REQUIRE_FALSE(host.lua().evaluate("pcall(files.read, 'data:/alpha/note.txt')").starts_with("true"));
    }

    THEN("unloading an addon leaves host scripts with the files they had")
    {
      manager.unload("alpha");
      REQUIRE(host.lua().evaluate("files.read('music:/song.txt')") == R"("la")");
    }
  }

  GIVEN("a trusted addon granted data: by a manager with no folder for it")
  {
    auto host = addon_host{"addons_no_data"};
    arude::script::module(host.lua(), "files")
      .function("read", [](const std::string& path) -> std::string { return path; })
      .path_param(1, arude::script::access::read);
    host.put_addon("alpha", mounts_main, R"(permissions = ["vfs.data"])");
    auto addons = host.discover();
    addons.front().trusted = true;
    auto manager = arude::script::addon_manager{host.lua()};
    manager.start(std::move(addons));

    THEN("it has no data: mount")
    {
      REQUIRE(host.take_notes() == std::vector<std::string>{"alpha addon", "alpha cannot read music"});
      REQUIRE(manager.permissions("alpha") == std::vector<std::string>{"vfs.data"});
    }
  }
}

namespace
{

// Declares three commands and implements two, one of which fails; notes what
// happens when it tries to implement what it may not.
inline constexpr auto delta_main = std::string_view{R"(
local commands = arude.commands
commands.implement("delta.greet", function() host.note("delta greets") end)
commands.implement("delta.fail", function() error("delta fails") end)
for _, attempt in ipairs({
  function() commands.implement("delta.greet", print) end,
  function() commands.implement("delta.undeclared", print) end,
  function() commands.implement("epsilon.wake", print) end,
  function() commands.implement(42, print) end,
  function() commands.implement("delta.missing", 42) end,
}) do
  local _, err = pcall(attempt)
  host.note((err:gsub("^.-:%d+: ", "")))
end
)"};

inline constexpr auto delta_manifest = std::string_view{R"(
[[addon.commands]]
id = "delta.greet"
title = "Greet"

[[addon.commands]]
id = "delta.fail"
title = "Fail"

[[addon.commands]]
id = "delta.missing"
title = "Missing"

[[addon.menus]]
slot = "main_menu"
command = "delta.greet"

[[addon.keybindings]]
command = "delta.greet"
key = "Ctrl+G"
)"};

inline constexpr auto epsilon_manifest = std::string_view{R"(
load_on_demand = true

[[addon.commands]]
id = "epsilon.wake"
title = "Wake"
)"};

} // namespace

SCENARIO("Addons implement the commands they declare, and the host runs them", "[script][addons]")
{
  GIVEN("delta, with three commands, and epsilon, loaded on demand, with one")
  {
    auto host = addon_host{"addons_commands"};
    host.put_addon("delta", delta_main, delta_manifest);
    host.put_addon(
      "epsilon",
      "arude.commands.implement('epsilon.wake', function() host.note('epsilon wakes') end)",
      epsilon_manifest);
    auto manager = arude::script::addon_manager{host.lua()};
    manager.start(host.discover());

    THEN("an addon implements only its own commands, once each")
    {
      REQUIRE(
        host.take_notes() == std::vector<std::string>{
                               "command 'delta.greet' is implemented already",
                               "command 'delta.undeclared' is not one addon delta declares",
                               "command 'epsilon.wake' is not one addon delta declares",
                               "arude.commands.implement takes a command's id as a string, not number",
                               "arude.commands.implement takes a function, not number",
                             });
      REQUIRE_FALSE(host.lua().evaluate("pcall(arude.commands.implement, 'delta.greet', print)").starts_with("true"));
    }

    THEN("both offer their contributions, epsilon before it is loaded")
    {
      const auto offered = manager.contributions();
      REQUIRE(offered.size() == 2);
      REQUIRE(offered[0].addon == "delta");
      REQUIRE(offered[0].commands.size() == 3);
      REQUIRE(offered[0].menus.front().command == "delta.greet");
      REQUIRE(offered[0].keybindings.front().key == "Ctrl+G");
      REQUIRE(offered[1].addon == "epsilon");
      REQUIRE(manager.state("epsilon") == arude::script::addon_state::resolved);
    }

    THEN("a command runs as its addon, and one that fails or is not implemented reports false")
    {
      std::ignore = host.take_notes();
      REQUIRE(manager.invoke("delta.greet"));
      REQUIRE(host.take_notes() == std::vector<std::string>{"delta greets"});
      REQUIRE_FALSE(manager.invoke("delta.fail"));
      REQUIRE_FALSE(manager.invoke("delta.missing"));
      const auto failures = host.failures();
      REQUIRE(failures.size() == 2);
      REQUIRE(failures[0].contains("Command delta.fail failed"));
      REQUIRE(failures[0].contains("delta fails"));
      REQUIRE(failures[1].contains("'delta.missing' is not implemented"));
      REQUIRE_THROWS_AS(manager.invoke("nobody.anything"), arude::script::exception_t);
    }

    THEN("a command of an addon loaded on demand loads it")
    {
      std::ignore = host.take_notes();
      REQUIRE(manager.invoke("epsilon.wake"));
      REQUIRE(manager.state("epsilon") == arude::script::addon_state::initialised);
      REQUIRE(host.take_notes() == std::vector<std::string>{"epsilon wakes"});
    }

    THEN("an unloaded addon offers nothing and runs nothing, and reloaded implements its commands afresh")
    {
      manager.unload("delta");
      REQUIRE_FALSE(manager.invoke("delta.greet"));
      REQUIRE(manager.contributions().size() == 1);
      REQUIRE(manager.load("delta"));
      std::ignore = host.take_notes();
      REQUIRE(manager.invoke("delta.greet"));
      REQUIRE(host.take_notes() == std::vector<std::string>{"delta greets"});
    }
  }
}

namespace
{

// Notes its settings as it starts, and each change it is told of.
inline constexpr auto zeta_main = std::string_view{R"(
local s = addon.settings
host.note(string.format("start %s %d %s %s", tostring(s.enabled), s.step, tostring(s.speed), s.label))
addon.sigs.settings_changed:connect(function(key, value)
  host.note("changed " .. key .. " " .. tostring(value) .. " " .. tostring(addon.settings[key]))
  if key == "label" and value == "boom" then error("zeta cannot take it") end
end)
assert(not pcall(function() addon.settings.step = 1 end))
assert(not pcall(function() addon.sigs.settings_changed = 1 end))
)"};

inline constexpr auto zeta_manifest = std::string_view{R"(
[[addon.settings]]
key = "enabled"
type = "boolean"
default = true
label = "Enabled"

[[addon.settings]]
key = "step"
type = "integer"
default = 100
min = 10
max = 5000
label = "Step"

[[addon.settings]]
key = "speed"
type = "number"
default = 1.5
label = "Speed"

[[addon.settings]]
key = "label"
type = "string"
default = "hello"
label = "Label"
)"};

} // namespace

SCENARIO("Addons read their settings, and are told when the user changes one", "[script][addons]")
{
  GIVEN("zeta, with four settings, one stored with a value of its own and one with a value that does not fit")
  {
    auto host = addon_host{"addons_settings"};
    const auto folder = test_helpers::temp_directory{"addons_settings_store"};
    test_helpers::write_text(
      folder.path() / "zeta.toml", "version = 1\n[values]\nstep = 250\nspeed = \"fast\"\nother = 1\n");
    host.put_addon("zeta", zeta_main, zeta_manifest);
    const auto options = arude::script::addon_manager_options{.settings = folder.path()};
    auto manager = arude::script::addon_manager{host.lua(), options};
    manager.start(host.discover());

    THEN("it starts with what was stored, and the default where nothing fitting was")
    {
      REQUIRE(manager.state("zeta") == arude::script::addon_state::initialised);
      REQUIRE(host.take_notes() == std::vector<std::string>{"start true 250 1.5 hello"});
      REQUIRE(std::get<std::int64_t>(manager.setting("zeta", "step")) == 250);
      REQUIRE(std::get<double>(manager.setting("zeta", "speed")) == 1.5);
      const auto failures = host.failures();
      REQUIRE(failures.size() == 1);
      REQUIRE(failures.front().contains("setting 'speed' was stored with a value not of its type"));
    }

    THEN("a change reaches it at once, and is stored")
    {
      std::ignore = host.take_notes();
      manager.setting("zeta", "enabled", false);
      manager.setting("zeta", "speed", std::int64_t{3});
      manager.setting("zeta", "label", std::string{"world"});
      REQUIRE(
        host.take_notes() == std::vector<std::string>{
                               "changed enabled false false",
                               "changed speed 3.0 3.0",
                               "changed label world world",
                             });
      auto host_again = addon_host{"addons_settings_again"};
      host_again.put_addon("zeta", zeta_main, zeta_manifest);
      auto reopened = arude::script::addon_manager{host_again.lua(), options};
      reopened.start(host_again.discover());
      REQUIRE(host_again.take_notes() == std::vector<std::string>{"start false 250 3.0 world"});
    }

    THEN("a value of the wrong type, outside the range, or for no setting is refused")
    {
      REQUIRE_THROWS_AS(manager.setting("zeta", "step", std::string{"x"}), arude::script::exception_t);
      REQUIRE_THROWS_AS(manager.setting("zeta", "step", std::int64_t{1}), arude::script::exception_t);
      REQUIRE_THROWS_AS(manager.setting("zeta", "nothing", true), arude::script::exception_t);
      REQUIRE_THROWS_AS(manager.setting("nobody", "step", true), arude::script::exception_t);
      REQUIRE_THROWS_AS(std::ignore = manager.setting("zeta", "nothing"), arude::script::exception_t);
      REQUIRE_THROWS_AS(std::ignore = manager.setting("nobody", "step"), arude::script::exception_t);
      REQUIRE(std::get<std::int64_t>(manager.setting("zeta", "step")) == 250);
    }

    THEN("a callback that fails is reported, and the value is kept")
    {
      const auto before = host.failures().size();
      manager.setting("zeta", "label", std::string{"boom"});
      const auto failures = host.failures();
      REQUIRE(failures.size() == before + 1);
      REQUIRE(failures.back().contains("zeta cannot take it"));
      REQUIRE(std::get<std::string>(manager.setting("zeta", "label")) == "boom");
    }

    THEN("a setting changed while the addon is not loaded is there when it loads")
    {
      manager.unload("zeta");
      std::ignore = host.take_notes();
      manager.setting("zeta", "step", std::int64_t{40});
      REQUIRE(manager.load("zeta"));
      REQUIRE(host.take_notes() == std::vector<std::string>{"start true 40 1.5 hello"});
    }
  }
}

SCENARIO("Contributions must name slots the application has and commands the addon can reach", "[script][addons]")
{
  GIVEN("addons whose menus, keys and panels name slots and commands, good and bad")
  {
    auto host = addon_host{"addons_contributions"};
    host.put_addon("eta", "", R"(
[[addon.commands]]
id = "eta.run"
title = "Run"

[[addon.menus]]
slot = "main_menu"
command = "eta.run"

[[addon.keybindings]]
command = "eta.run"
key = "F5"
)");
    host.put_addon("theta", "", R"(dependencies = ["eta"]

[[addon.menus]]
slot = "main_menu"
command = "eta.run"

[[addon.panels]]
id = "theta.overlay"
slot = "video_overlay"
qml = "overlay.qml"
)");
    host.put("theta", "overlay.qml", "Item {}");
    host.put_addon("iota", "", R"(
[[addon.commands]]
id = "iota.run"
title = "Run"

[[addon.menus]]
slot = "nowhere"
command = "iota.run"
)");
    host.put_addon("kappa", "", R"(
[[addon.keybindings]]
command = "eta.run"
key = "F6"
)");
    host.put_addon("lambda", "", R"(dependencies = ["iota"])");
    host.put_addon("mu", "", R"(
[[addon.panels]]
id = "mu.overlay"
slot = "nowhere"
qml = "overlay.qml"
)");
    host.put("mu", "overlay.qml", "Item {}");
    host.put_addon("nu", "", R"(
[[addon.menus]]
slot = "main_menu"
command = "nu.missing"
)");
    auto manager = arude::script::addon_manager{
      host.lua(), arude::script::addon_manager_options{.slots = {"main_menu", "video_overlay"}}};
    manager.start(host.discover());

    THEN("an addon naming what it may name loads, and one naming more fails with what depends on it")
    {
      REQUIRE(manager.state("eta") == arude::script::addon_state::initialised);
      REQUIRE(manager.state("theta") == arude::script::addon_state::initialised);
      REQUIRE(manager.failure("iota").contains("slot 'nowhere'"));
      REQUIRE(manager.failure("kappa").contains("command 'eta.run', which neither it nor its dependencies declare"));
      REQUIRE(manager.failure("lambda") == "it needs iota, which failed");
      REQUIRE(manager.failure("mu").contains("panel mu.overlay names slot 'nowhere'"));
      REQUIRE(manager.failure("nu").contains("command 'nu.missing'"));
      REQUIRE_FALSE(manager.load("iota"));
      REQUIRE_FALSE(manager.load("lambda"));
      REQUIRE(manager.contributions().size() == 2);
    }
  }
}
