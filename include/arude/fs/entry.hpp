///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// What a scan records about one entry of a directory tree:
/// arude::fs::entry_type, arude::fs::file_id and arude::fs::entry.
///
#pragma once

#include <compare>
#include <cstdint>
#include <filesystem>

namespace arude::fs
{

///
/// What kind of thing an entry is. Symbolic links are never followed, so a
/// link to a directory is a symlink and its target is not scanned.
///
enum class entry_type : std::uint8_t
{
  file,      ///< A regular file.
  directory, ///< A directory.
  symlink,   ///< A symbolic link, or on Windows any reparse point.
  other      ///< Anything else: a device, a socket, a pipe.
};

///
/// The identity of a file on its filesystem, independent of its path: the
/// device and inode number on POSIX, the volume serial number and file ID on
/// Windows. A rename keeps it, which is how a move is told apart from a
/// removal and a creation.
///
/// All zero where the filesystem does not provide one; a zero id never
/// matches, so such an entry is never reported as moved.
///
struct file_id final
{
  std::uint64_t device = 0; ///< The device or volume.
  std::uint64_t index = 0;  ///< The inode number or file ID within it.

  ///
  /// Ordered, so ids can key a map.
  /// \return The ordering, device first.
  ///
  auto operator<=>(const file_id&) const -> std::strong_ordering = default;
};

///
/// The state of one entry, as a scan read it.
///
/// This is what decides whether an entry has changed between two scans, much
/// as git's index decides it for a working tree: a different type, size,
/// modification time or identity is a change, and anything else, permissions
/// and access time among them, is not.
///
/// On Windows a directory's modification time is not recorded, so a
/// directory is reported modified there only when its identity changes. NTFS
/// updates the time in the parent directory's listing only lazily, so that it
/// would seem to change between two scans with nothing changed.
///
struct entry final
{
  entry_type type = entry_type::other;      ///< What kind of thing it is.
  std::uint64_t size = 0;                   ///< Its size in bytes; 0 for a directory.
  std::filesystem::file_time_type modified; ///< When its contents were last written; zero for a directory on Windows.
  file_id id = {};                          ///< Its identity on the filesystem.

  ///
  /// Equal when every field is.
  /// \return Whether the two are equal.
  ///
  auto operator==(const entry&) const -> bool = default;
};

} // namespace arude::fs
