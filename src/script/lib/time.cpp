///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude.time: a monotonic clock for measuring, and the wall clock.
///
#include "arude/script/bind.hpp"
#include "script/lib/base_library.hpp"

#include <lua.h>

#include <chrono>
#include <source_location>

namespace arude::script::detail
{

///
///
auto register_time(lua_State& state) -> void
{
  open_module<void>(state, "arude.time", nullptr, std::source_location::current())
    .doc("Clocks: a monotonic one for measuring, and the wall clock.")
    .function(
      "now",
      [] -> double
      { return std::chrono::duration<double>{std::chrono::steady_clock::now().time_since_epoch()}.count(); })
    .doc(
      "Seconds on a clock that never goes back, from an arbitrary start. Only differences between two readings "
      "mean anything.")
    .function(
      "wall",
      [] -> double
      { return std::chrono::duration<double>{std::chrono::system_clock::now().time_since_epoch()}.count(); })
    .doc("Seconds since 1970-01-01 UTC on the wall clock, which can jump when the system clock is set.");
}

} // namespace arude::script::detail
