///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The files box: a full userdata holding a std::shared_ptr to a vfs, which
/// the collector releases. require(), load() and arude.vfs keep one as an
/// upvalue, so each environment reaches its own files.
///
#pragma once

#include <lua.h>

#include <memory>

namespace arude::script
{

// Only held through a pointer here; the full type is in arude/script/vfs.hpp.
class vfs;

} // namespace arude::script

namespace arude::script::detail
{

///
/// Adds the metatable every files box has, whose __gc releases the files.
/// \param state The state.
///
auto register_files_box(lua_State& state) -> void;

///
/// Pushes a files box. Raises a Lua error if it cannot be allocated.
/// \param state The state, with register_files_box() run on it.
/// \param files The files; never null.
///
auto push_files_box(lua_State& state, std::shared_ptr<vfs> files) -> void;

///
/// \param state The state.
/// \param index Where a files box is; nothing else may be there.
/// \return The files in it.
///
[[nodiscard]] auto files_in_box(lua_State& state, int index) -> const vfs&;

} // namespace arude::script::detail
