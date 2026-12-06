///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "script/lib/base_library.hpp"

#include "arude/script/bind.hpp"
#include "arude/script/context_options.hpp"

#include <lua.h>

#include <source_location>

namespace arude::script::detail
{

///
///
auto register_base_library(lua_State& state, const context_options& options) -> void
{
  open_module<void>(state, "arude", nullptr, std::source_location::current())
    .doc(
      "The base library every script has: logging, inspecting values, clocks, and what the host says about "
      "itself.");
  register_log(state);
  register_inspect(state);
  register_info(state, options.application);
  register_time(state);
  register_traceback(state);
  register_enum(state);
}

} // namespace arude::script::detail
