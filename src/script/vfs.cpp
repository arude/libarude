///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "arude/script/vfs.hpp"

#include "arude/script/script_error.hpp"
#include "arude/script/vfs_backend.hpp"

#include <algorithm>
#include <array>
#include <expected>
#include <format>
#include <memory>
#include <optional>
#include <ranges>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>

namespace arude::script
{
namespace
{

// What separates a mount's name from the path inside it.
inline constexpr auto mount_separator = std::string_view{":/"};

// The characters no part of a path may hold, besides control characters.
inline constexpr auto forbidden_characters = std::string_view{"\\<>:\"|?*"};

// The names Windows reserves for devices, which no file can have there, with
// or without an extension.
inline constexpr auto reserved_names =
  std::array<std::string_view, 22>{"CON",  "PRN",  "AUX",  "NUL",  "COM1", "COM2", "COM3", "COM4",
                                   "COM5", "COM6", "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3",
                                   "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"};

///
/// A virtual path taken apart.
///
struct split_path final
{
  ///
  /// The mount's name.
  ///
  std::string_view mount;

  ///
  /// The path inside the mount.
  ///
  std::string_view relative;
};

///
/// \param part One part of a path.
/// \return Whether Windows reserves it, ignoring case and any extension.
///
auto is_reserved(const std::string_view part) -> bool
{
  const auto stem = part.substr(0, part.find('.'));
  return std::ranges::any_of(
    reserved_names,
    [stem](const std::string_view reserved) -> bool
    {
      return std::ranges::equal(
        stem,
        reserved,
        [](const char lhs, const char rhs) -> bool
        { return (lhs >= 'a' && lhs <= 'z' ? lhs - 'a' + 'A' : lhs) == rhs; });
    });
}

///
/// \param part One part of a path.
/// \return Whether it keeps the rules.
///
auto is_valid_part(const std::string_view part) -> bool
{
  if(part.empty() || part == "." || part == ".." || part.back() == '.' || part.back() == ' ')
  {
    return false;
  }
  const auto bad = [](const char c) -> bool
  { return static_cast<unsigned char>(c) < 0x20 || forbidden_characters.contains(c); };
  return std::ranges::none_of(part, bad) && !is_reserved(part);
}

///
/// \param path A virtual path.
/// \return Its mount and relative path, or nothing if it breaks the rules.
///
auto split(const std::string_view path) -> std::optional<split_path>
{
  const auto at = path.find(mount_separator);
  if(at == std::string_view::npos)
  {
    return std::nullopt;
  }
  const auto parts = split_path{.mount = path.substr(0, at), .relative = path.substr(at + mount_separator.size())};
  // An empty path would split into no parts at all, so nothing below would
  // refuse it.
  if(!vfs::is_valid_mount_name(parts.mount) || parts.relative.empty())
  {
    return std::nullopt;
  }
  for(const auto part : parts.relative | std::views::split('/'))
  {
    if(!is_valid_part(std::string_view{part.begin(), part.end()}))
    {
      return std::nullopt;
    }
  }
  return parts;
}

} // namespace

///
///
auto vfs::mount(std::string name, std::shared_ptr<const vfs_backend> backend, const std::source_location loc) -> void
{
  if(!is_valid_mount_name(name))
  {
    throw exception_t{std::format("'{}' is not a mount name", name), script_error::invalid_path, loc};
  }
  if(!backend)
  {
    throw exception_t{std::format("mount '{}' has no backend", name), script_error::invalid_path, loc};
  }
  if(mounts_.contains(name))
  {
    throw exception_t{std::format("there is a mount named '{}' already", name), script_error::invalid_path, loc};
  }
  mounts_.emplace(std::move(name), std::move(backend));
}

///
///
auto vfs::unmount(const std::string_view name) -> bool
{
  const auto found = mounts_.find(name);
  if(found == mounts_.end())
  {
    return false;
  }
  mounts_.erase(found);
  return true;
}

///
///
auto vfs::is_mounted(const std::string_view name) const -> bool
{
  return mounts_.contains(name);
}

///
///
auto vfs::allows(const std::string_view path, const access mode) const -> bool
{
  const auto parts = split(path);
  if(!parts)
  {
    return false;
  }
  const auto mount = mounts_.find(parts->mount);
  return mount != mounts_.end() && (mode == access::read || mount->second->is_writable());
}

///
///
auto vfs::read(const std::string_view path, const std::source_location loc) const
  -> std::expected<std::string, script_error>
{
  const auto parts = split(path);
  if(!parts)
  {
    throw exception_t{std::format("'{}' is not a valid virtual path", path), script_error::invalid_path, loc};
  }
  const auto found = mounts_.find(parts->mount);
  if(found == mounts_.end())
  {
    throw exception_t{std::format("'{}' names no mount", path), script_error::invalid_path, loc};
  }
  return found->second->read(parts->relative);
}

///
///
auto vfs::is_valid_path(const std::string_view path) -> bool
{
  return split(path).has_value();
}

///
///
auto vfs::is_valid_mount_name(const std::string_view name) -> bool
{
  const auto lower = [](const char c) -> bool { return c >= 'a' && c <= 'z'; };
  return !name.empty() &&
         lower(name.front()) &&
         std::ranges::all_of(
           name, [&](const char c) -> bool { return lower(c) || (c >= '0' && c <= '9') || c == '_'; });
}

} // namespace arude::script
