///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// A host running addons, as an application does:
///
///     arude_addon_host_example <addons folder> [work folder]
///
/// It copies the addons to the work folder, a temporary one if none is given,
/// binds a module player with a function and a signal, and starts an
/// addon_manager on them. Then it
///  1. runs a command and changes a setting, as a menu and a settings page do,
///  2. emits the signal and moves the clock on, which both addons hear,
///  3. edits one of the counter's files and reloads the counter,
///  4. emits and moves the clock on again, checking that the counter's old
///     connection and timer went with its old code,
///  5. stops, which saves the greeter's saved variables.
/// It fails if anything the counter registered survives the reload.
///
#include "arude/enum.hpp"
#include "arude/exception_report.hpp"
#include "arude/script/addon/addon_locations.hpp"
#include "arude/script/addon/addon_manager.hpp"
#include "arude/script/bind.hpp"
#include "arude/script/context.hpp"
#include "arude/script/context_options.hpp"
#include "arude/script/folder_backend.hpp"
#include "arude/sigslot/sig.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <ios>
#include <memory>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace
{

using namespace std::chrono_literals;

///
/// What player.show() showed, and whether what was expected was.
///
class screen final
{
public:
  ///
  /// Shows a line, as player.show() does.
  /// \param line The line.
  ///
  auto show(const std::string& line) -> void;

  ///
  /// Checks that the lines shown since the last check are the ones
  /// expected, in any order, and forgets them.
  /// \param step What was done, for the report.
  /// \param expected The lines.
  ///
  auto expect(std::string_view step, std::vector<std::string> expected) -> void;

  ///
  /// \return Whether every check passed.
  ///
  [[nodiscard]] auto passed() const -> bool { return passed_; }

private:
  std::vector<std::string> shown_;
  bool passed_ = true;
};

///
///
auto screen::show(const std::string& line) -> void
{
  std::println("  | {}", line);
  shown_.push_back(line);
}

///
///
auto screen::expect(const std::string_view step, std::vector<std::string> expected) -> void
{
  std::ranges::sort(expected);
  auto shown = std::exchange(shown_, {});
  std::ranges::sort(shown);
  if(shown != expected)
  {
    passed_ = false;
    std::println(stderr, "{}: expected {} line(s), and got {}:", step, expected.size(), shown.size());
    for(const auto& line : shown)
    {
      std::println(stderr, "  {}", line);
    }
  }
}

///
/// Writes a file.
/// \param path The file.
/// \param text What it holds.
///
auto write_file(const std::filesystem::path& path, const std::string_view text) -> void
{
  auto file = std::ofstream{path, std::ios::binary | std::ios::trunc};
  file << text;
}

///
/// Runs the example.
/// \param addons The folder of addons to copy.
/// \param work Where to copy them, and keep what they store.
/// \return Whether every check passed.
///
auto run(const std::filesystem::path& addons, const std::filesystem::path& work) -> bool
{
  std::filesystem::remove_all(work);
  std::filesystem::create_directories(work);
  std::filesystem::copy(addons, work / "addons", std::filesystem::copy_options::recursive);

  // What the context's bindings and the manager's slots reach, so declared
  // before them, to outlive them.
  auto display = screen{};
  auto position_changed = arude::sigslot::sig<void(double)>{};
  auto now = std::chrono::steady_clock::time_point{} + 1h;

  auto lua = arude::script::context::create(
    arude::script::context_options{.clock = [&now] -> std::chrono::steady_clock::time_point { return now; }});
  arude::script::module(lua, "player")
    .doc("The host's player.")
    .function("show", [&display](const std::string& line) -> void { display.show(line); })
    .doc("Shows a line to the user.")
    .signal("position_changed", position_changed)
    .doc("The playback position moved, in seconds.");

  const auto locations = std::vector{
    arude::script::addon_location{
                                  .origin = arude::script::addon_origin::user,
                                  .files = std::make_shared<arude::script::folder_backend>(work / "addons")}
  };
  auto found = arude::script::discover_addons(locations, arude::script::application_info{});
  for(const auto& problem : found.problems)
  {
    std::println(stderr, "addon {}: {}", problem.id, problem.message);
  }

  auto manager = arude::script::addon_manager{
    lua,
    arude::script::addon_manager_options{
                                         .saved_variables = work / "saved",
                                         .settings = work / "settings",
                                         .data = work / "data",
                                         .slots = {"main_menu"},
                                         // An application asks the user here.
      .grant = [](const arude::script::discovered_addon& addon, const std::string_view permission) -> bool
      {
        std::println("  {} asks for {}: granted", addon.manifest.id, permission);
        return true;
      }, }
  };
  const auto connection = manager.sigs().state_changed.connect(
    [](const std::string& id, const arude::script::addon_state state) -> void
    { std::println("  {} is {}", id, arude::enum_name(state)); });

  std::println("Starting");
  manager.start(std::move(found.addons));
  display.expect("starting", {});

  std::println("Running a command, as a menu does, and changing a setting");
  std::ignore = manager.invoke("greeter.greet");
  manager.setting("greeter", "greeting", std::string{"Howdy"});
  std::ignore = manager.invoke("greeter.greet");
  display.expect(
    "the command and the setting",
    {"Hello from greeter, run 1", "greeter now says Howdy", "Howdy from greeter, run 1"});

  std::println("Playing for a second");
  position_changed(1.5);
  // In two steps, so the counter's 2 Hz tick runs twice; it does not catch
  // up on ticks it missed.
  for(auto step = 0; step < 2; ++step)
  {
    now += 500ms;
    std::ignore = lua.run_due(now);
    std::ignore = manager.run_due(now);
  }
  display.expect("playing", {"greeter heard 1.5", "counter v1 heard 1.5", "counter v1 timer"});

  std::println("Editing the counter and reloading it");
  write_file(work / "addons" / "counter" / "version.lua", "return 'v2'\n");
  std::ignore = manager.reload("counter");
  display.expect("reloading", {"counter v1 shuts down after 2 ticks"});

  std::println("Playing for another second");
  position_changed(3.0);
  now += 1s;
  std::ignore = lua.run_due(now);
  display.expect("playing after the reload", {"greeter heard 3.0", "counter v2 heard 3.0", "counter v2 timer"});

  std::println("Stopping");
  manager.stop();
  display.expect("stopping", {"counter v2 shuts down after 0 ticks"});
  const auto kept = std::filesystem::exists(work / "saved" / "greeter.toml") &&
                    std::filesystem::exists(work / "data" / "greeter" / "greetings.txt") &&
                    std::filesystem::exists(work / "settings" / "greeter.toml");
  if(!kept)
  {
    std::println(stderr, "the greeter's saved variables, settings or data were not kept");
  }
  return display.passed() && kept;
}

} // namespace

///
///
auto main(const int argc, char** const argv) -> int
{
  try
  {
    const auto arguments = std::span{argv, static_cast<std::size_t>(argc)};
    if(arguments.size() < 2)
    {
      std::println(stderr, "usage: arude_addon_host_example <addons folder> [work folder]");
      return EXIT_FAILURE;
    }
    const auto work = arguments.size() > 2 ? std::filesystem::path{arguments[2]}
                                           : std::filesystem::temp_directory_path() / "arude_addon_host_example";
    if(!run(arguments[1], work))
    {
      return EXIT_FAILURE;
    }
    std::println("Nothing the counter registered survived its reload.");
    return EXIT_SUCCESS;
  }
  catch(...)
  {
    // The report can itself throw, out of memory or writing to stderr, and
    // nothing may leave main().
    try
    {
      std::println(stderr, "{}", arude::exception_report());
    }
    catch(...) // NOLINT(bugprone-empty-catch): There is nowhere left to report to.
    {
    }
    return EXIT_FAILURE;
  }
}
