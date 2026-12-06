///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include <string>

namespace arude::script
{

// Only taken by reference here; the full type is in arude/script/registry.hpp.
class registry;

} // namespace arude::script

namespace arude::script
{

///
/// Writes Lua Language Server stubs for everything a registry describes: a
/// "---@meta" file declaring each module, function, value, enumeration,
/// aggregate and type, with its documentation, so that an editor completes
/// and checks scripts against the host's API. Write the result to a .lua
/// file in the workspace's library path; it is meant to be regenerated, not
/// edited.
///
/// Lua Language Server cannot say that something is read-only, so a
/// property or field that cannot be written says so in its description.
///
/// \param bindings What is bound; context::bindings() for a context.
/// \return The text of the stub file.
///
[[nodiscard]] auto generate_stubs(const registry& bindings) -> std::string;

} // namespace arude::script
