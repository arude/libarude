///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

///
/// Umbrella header pulling in the whole of libarude.
/// Convenient for consumers that want everything; prefer including the
/// individual headers where compile time matters.
///

// IWYU pragma: begin_exports
#include "arude/enum.hpp"
#include "arude/exception.hpp"
#include "arude/exception_report.hpp"
#include "arude/exec.hpp"
#include "arude/fs.hpp"
#include "arude/function_signature.hpp"
#include "arude/hello_world.hpp"
#include "arude/log.hpp"
#include "arude/log_config.hpp"
#include "arude/non_owning_t.hpp"
#include "arude/noncopyable.hpp"
#include "arude/pimpl_owner.hpp"
#include "arude/signal_owner.hpp"
#include "arude/sigslot.hpp"
#include "arude/type_key.hpp"
#include "arude/type_name.hpp"
#include "arude/type_traits.hpp"

// Configuration support is part of libarude, so it is included unless the
// build has declined it — ARUDE_NO_CONFIG is what the build defines to say
// that reflect-cpp and toml++ are not there to be included.
#if !(defined ARUDE_NO_CONFIG)
  #include "arude/config.hpp"
#endif // #if !(defined ARUDE_NO_CONFIG)

// Scripting is included unless the build has declined it, as with the
// configuration support: ARUDE_NO_SCRIPT is what the build defines to say that
// Lua was not built.
#if !(defined ARUDE_NO_SCRIPT)
  #include "arude/script.hpp"
#endif // #if !(defined ARUDE_NO_SCRIPT)

// The SQLite wrapper is opt-in, so the guard goes the other way round:
// ARUDE_ENABLE_SQLITE is what the build defines to say it was built.
#if (defined ARUDE_ENABLE_SQLITE)
  #include "arude/sqlite.hpp"
#endif // #if (defined ARUDE_ENABLE_SQLITE)

// The networking is optional as the configuration support is: ARUDE_NO_NET
// declines it.
#if !(defined ARUDE_NO_NET)
  #include "arude/net.hpp"
#endif // #if !(defined ARUDE_NO_NET)
// IWYU pragma: end_exports

///
/// Root namespace for everything libarude provides.
/// Documented here so Doxygen produces a namespace index; without it the API
/// is only reachable through the per-file pages.
///
namespace arude
{

}
