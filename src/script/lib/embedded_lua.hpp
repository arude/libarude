///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The Lua files of the base library, compiled into libarude. Their source is
/// generated from src/script/lua by cmake/embed_lua.cmake.
///
#pragma once

#include <span>
#include <string_view>

namespace arude::script::detail
{

///
/// One embedded Lua file.
///
struct embedded_chunk final
{
  ///
  /// The module's name, the file's without .lua.
  ///
  std::string_view name;

  ///
  /// The file's path in the repository, which chunk names and tracebacks use.
  ///
  std::string_view path;

  ///
  /// The file's text.
  ///
  std::string_view source;
};

///
/// \return Every embedded Lua file.
///
auto embedded_chunks() -> std::span<const embedded_chunk>;

} // namespace arude::script::detail
