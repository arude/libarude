///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// A host to attach VS Code to:
///
///     arude_debug_host_example <addons folder> [port]
///
/// It runs the addon host example's addons from where they are, so that a
/// breakpoint set in their files is hit. It binds the same module player,
/// with a property volume besides, and listens for a debugger on port 4711,
/// or the one given. Twice a second it moves the playback position on and
/// shows it with the volume, until Enter is pressed.
///
/// Open examples/script in VS Code, run "Attach to the debug host example",
/// and set a breakpoint in addons/greeter/main.lua. When it stops, change
/// player.volume under Shared, and the host shows the new volume.
///
#include "arude/exception_report.hpp"
#include "arude/script/addon/addon_locations.hpp"
#include "arude/script/addon/addon_manager.hpp"
#include "arude/script/bind.hpp"
#include "arude/script/context.hpp"
#include "arude/script/context_options.hpp"
#include "arude/script/debug/dap_server.hpp"
#include "arude/script/engine.hpp"
#include "arude/script/folder_backend.hpp"
#include "arude/sigslot/sig.hpp"

#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <print>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace
{

using namespace std::chrono_literals;

///
/// What the module player binds. Touched on the core thread alone.
///
struct player_state final
{
  double position = 0.0;                              ///< The playback position, in seconds.
  int volume = 30;                                    ///< The volume, in percent.
  arude::sigslot::sig<void(double)> position_changed; ///< The position moved.
};

///
/// Binds the module, and starts the addons, on the core thread.
/// \param core The core state.
/// \param player What the module binds.
/// \param addons The folder of addons.
/// \param work Where the addons keep what they store.
/// \return The addon manager.
///
auto start_addons(
  arude::script::context& core,
  player_state& player,
  const std::filesystem::path& addons,
  const std::filesystem::path& work) -> std::unique_ptr<arude::script::addon_manager>
{
  arude::script::module(core, "player")
    .doc("The host's player.")
    .function("show", [](const std::string& line) -> void { std::println("  | {}", line); })
    .doc("Shows a line to the user.")
    .property(
      "volume",
      [&player] -> int { return player.volume; },
      [&player](const int volume) -> void { player.volume = volume; })
    .doc("The volume, in percent.")
    .signal("position_changed", player.position_changed)
    .doc("The playback position moved, in seconds.");

  auto manager = std::make_unique<arude::script::addon_manager>(
    core,
    arude::script::addon_manager_options{
      .saved_variables = work / "saved",
      .settings = work / "settings",
      .data = work / "data",
      .slots = {"main_menu"},
      // An application asks the user here.
      .grant = [](
                 [[maybe_unused]] const arude::script::discovered_addon& addon,
                 [[maybe_unused]] const std::string_view permission) -> bool { return true; },
    });
  const auto locations = std::vector{
    arude::script::addon_location{
                                  .origin = arude::script::addon_origin::user, .files = std::make_shared<arude::script::folder_backend>(addons)}
  };
  auto found = arude::script::discover_addons(locations, arude::script::application_info{});
  for(const auto& problem : found.problems)
  {
    std::println(stderr, "addon {}: {}", problem.id, problem.message);
  }
  manager->start(std::move(found.addons));
  return manager;
}

///
/// Runs the example until Enter is pressed.
/// \param addons The folder of addons.
/// \param port The port to listen on.
///
auto run(const std::filesystem::path& addons, const std::uint16_t port) -> void
{
  const auto work = std::filesystem::temp_directory_path() / "arude_debug_host_example";
  std::filesystem::create_directories(work);

  // Declared before the engine, to outlive the bindings that reach it.
  auto player = player_state{};
  auto lua = arude::script::engine::start();
  auto manager = std::unique_ptr<arude::script::addon_manager>{};
  lua.call([&](arude::script::context& core) -> void { manager = start_addons(core, player, addons, work); });

  auto server = std::optional{arude::script::dap_server::listen(lua, port)};
  std::println("Listening for a debugger on port {}. Press Enter to stop.", server->port());

  auto ticker = std::jthread{
    [&lua, &player, &manager](const std::stop_token& stop) -> void
    {
      while(!stop.stop_requested())
      {
        std::this_thread::sleep_for(500ms);
        lua.post(
          [&player, &manager](arude::script::context& core) -> void
          {
            player.position += 0.5;
            std::println("Position {:.1f} s, volume {}", player.position, player.volume);
            player.position_changed(player.position);
            const auto now = std::chrono::steady_clock::now();
            std::ignore = core.run_due(now);
            std::ignore = manager->run_due(now);
          });
      }
    }};

  std::ignore = std::getchar();
  ticker.request_stop();
  ticker.join();
  // The server first, which lets a script held at a breakpoint go on; then
  // the manager, on the core thread, after the ticks already posted.
  server.reset();
  lua.call([&manager]([[maybe_unused]] arude::script::context& core) -> void { manager = nullptr; });
}

///
/// \param text A port, as given on the command line.
/// \return It; none if it is not one.
///
auto parse_port(const std::string_view text) -> std::optional<std::uint16_t>
{
  auto port = std::uint16_t{0};
  if(const auto [rest, error] = std::from_chars(text.data(), text.data() + text.size(), port);
     error != std::errc{} || rest != text.data() + text.size())
  {
    return std::nullopt;
  }
  return port;
}

} // namespace

///
///
auto main(const int argc, char** const argv) -> int
{
  try
  {
    const auto arguments = std::span{argv, static_cast<std::size_t>(argc)};
    const auto port = arguments.size() > 2 ? parse_port(arguments[2]) : arude::script::dap_server::default_port;
    if(arguments.size() < 2 || !port)
    {
      std::println(stderr, "usage: arude_debug_host_example <addons folder> [port]");
      return EXIT_FAILURE;
    }
    run(arguments[1], *port);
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
