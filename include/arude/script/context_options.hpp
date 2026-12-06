///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// How an arude::script::context is created: arude::script::context_options,
/// and arude::script::application_info, what it tells scripts about the host.
///
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace arude::script
{

///
/// What the host tells its scripts about itself.
///
struct application_info final
{
  ///
  /// The application's name.
  ///
  std::string name;

  ///
  /// The application's version, written however the application writes it.
  ///
  std::string version;

  ///
  /// The scripting API level the application provides. Addons say which level
  /// they were written for, and the level rises whenever the API changes.
  ///
  std::uint32_t api_level = 1;

  ///
  /// The oldest API level the application still accepts addons for. An addon
  /// written for a level outside [oldest_api_level, api_level] is not loaded.
  ///
  std::uint32_t oldest_api_level = 1;
};

///
/// How a context is created: what it may use, and what it tells scripts.
///
struct context_options final
{
  ///
  /// The memory a context may hold by default: 64 MiB.
  ///
  static constexpr auto default_memory_limit = std::size_t{64} * 1024 * 1024;

  ///
  /// How long one call into Lua may run by default.
  ///
  static constexpr auto default_time_limit = std::chrono::milliseconds{1000};

  ///
  /// The bytes Lua may hold at once, everything the state allocates included.
  /// An allocation beyond it fails, which Lua raises as a memory error that a
  /// script sees like any other. Zero means no limit.
  ///
  std::size_t memory_limit = default_memory_limit;

  ///
  /// How long one call into Lua may run, counted from the outermost call:
  /// Lua calling C++ calling Lua again shares the outer call's time. A script
  /// that runs over is stopped with a "script ran too long" error, raised again
  /// at once if the script catches it, until the outermost call has returned.
  /// Zero means no limit.
  ///
  std::chrono::milliseconds time_limit = default_time_limit;

  ///
  /// What scripts are told about the application.
  ///
  application_info application;

  ///
  /// The clock tasks, timers and arude.time.now() read; empty for
  /// std::chrono::steady_clock. A test gives a clock of its own to drive
  /// them, with context::run_due(). Called on the context's thread.
  ///
  std::function<std::chrono::steady_clock::time_point()> clock;
};

} // namespace arude::script
