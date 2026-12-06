///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include <optional>
#include <string_view>

namespace arude::script::detail
{

///
/// Where a chunk loaded from a file came from.
///
struct chunk_location final
{
  std::string_view owner; ///< The id of the addon whose file it is; empty for the host's.
  std::string_view path;  ///< Its virtual path, as in "addon:/main.lua".
};

///
/// Says where a chunk came from, by its name: "@addon:/util.lua" for one of
/// the host's files, "@greeter:addon:/main.lua" for an addon's.
/// \param source The chunk's name, as Lua keeps it.
/// \return Where it came from; nothing for a chunk that is not a file, such
///         as "=evaluate".
///
[[nodiscard]] inline auto locate_chunk(std::string_view source) -> std::optional<chunk_location>
{
  if(!source.starts_with('@'))
  {
    return {};
  }
  source.remove_prefix(1);
  const auto mount_end = source.find(":/");
  if(mount_end == std::string_view::npos)
  {
    return {};
  }
  const auto owner_end = source.substr(0, mount_end).find(':');
  if(owner_end == std::string_view::npos)
  {
    return chunk_location{.owner = {}, .path = source};
  }
  return chunk_location{.owner = source.substr(0, owner_end), .path = source.substr(owner_end + 1)};
}

} // namespace arude::script::detail
