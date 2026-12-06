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
#include "arude/script/detail/binding.hpp"
#include "script/lib/embedded_lua.hpp"

#include <lua.h>

#include <format>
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
  register_signals(state);
  register_tasks(state);

  // The prelude adds the other embedded files, the parts written in Lua; their
  // descriptors come from the annotations in their source. A file whose
  // comment does not name it as a module of arude is internal, as the prelude
  // and the ledger are, and scripts never see it.
  for(const auto& chunk : embedded_chunks())
  {
    const auto path = std::format("arude.{}", chunk.name);
    if(chunk.source.contains(std::format("\n--- {}: ", path)))
    {
      describe_lua_module(registry_of(state), path, chunk.source);
    }
  }
}

} // namespace arude::script::detail
