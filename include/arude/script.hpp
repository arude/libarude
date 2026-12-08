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
/// Umbrella header for libarude's Lua scripting.
///
/// Include this one rather than the headers below. There unless the library
/// was built with ARUDE_NO_SCRIPT, which the build then defines for its
/// consumers as well. An arude::script::context is one sandboxed Lua state:
///
/// ```cpp
/// auto lua = arude::script::context::create();
/// lua.run("greeting = 'hello'", "setup");
/// ```
///
/// Lua 5.5 is compiled into libarude, as C++, and is not visible in these
/// headers. A host that binds its own C++ into Lua includes
/// arude/script/bind.hpp as well, the one header that brings in Lua and
/// LuaBridge3. Every error arrives as an arude::script::exception_t carrying a
/// script_error. The design, and what is still to come, is in
/// docs/script-plan.md.
///

// IWYU pragma: begin_exports
#include "arude/script/addon/addon_locations.hpp"
#include "arude/script/addon/addon_manager.hpp"
#include "arude/script/addon/addon_manifest.hpp"
#include "arude/script/addon/addon_resolution.hpp"
#include "arude/script/addon/addon_version.hpp"
#include "arude/script/context.hpp"
#include "arude/script/context_options.hpp"
#include "arude/script/debug/debug_session.hpp"
#include "arude/script/engine.hpp"
#include "arude/script/folder_backend.hpp"
#include "arude/script/generate_stubs.hpp"
#include "arude/script/gui_dispatcher.hpp"
#include "arude/script/quota_backend.hpp"
#include "arude/script/registry.hpp"
#include "arude/script/script_error.hpp"
#include "arude/script/vfs.hpp"
#include "arude/script/vfs_backend.hpp"

// The debug server is built on Asio, which a build with ARUDE_NO_NET has not
// fetched, so it has no debug server either.
#if !(defined ARUDE_NO_NET)
  #include "arude/script/debug/dap_server.hpp"
#endif // #if !(defined ARUDE_NO_NET)
// IWYU pragma: end_exports

///
/// Lua scripting, sandboxed: contexts, the base library every script gets,
/// and, as the framework grows, bindings, signals and addons.
///
namespace arude::script
{

}
