///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The platform half of a scan: arude::fs::detail::directory_item,
/// arude::fs::detail::read_directory() and arude::fs::detail::read_entry(),
/// defined once for POSIX and once for Windows.
///
#pragma once

#include "arude/fs/entry.hpp"

#include <filesystem>
#include <system_error>
#include <vector>

namespace arude::fs::detail
{

///
/// One entry of a directory, as read_directory() returns it.
///
struct directory_item final
{
  std::filesystem::path name; ///< The entry's name within the directory.
  entry state = {};           ///< Its state.
};

///
/// Reads the entries of one directory, without descending into any of them
/// and without following symbolic links.
///
/// This is the one place a scan touches the operating system, and it reads
/// each entry's identity along with the rest, which std::filesystem does not
/// offer: on POSIX with one fstatat() per entry, on Windows with the file IDs
/// the directory listing itself carries.
///
/// "." and ".." are left out. An entry that disappears between being listed
/// and being examined is left out too, rather than being an error.
///
/// \param directory The directory.
/// \param error Set to why the directory could not be read, or cleared.
/// \return Its entries, in no particular order; what was read before an error
///         interrupted the listing, if one did.
/// \throws std::bad_alloc If memory runs out.
///
[[nodiscard]] auto read_directory(const std::filesystem::path& directory, std::error_code& error)
  -> std::vector<directory_item>;

///
/// Reads one entry, without following it if it is a symbolic link, as
/// read_directory() reads each entry of a directory.
/// \param path The entry.
/// \param error Set to why it could not be read, or cleared.
/// \return The entry; meaningless if error is set.
///
[[nodiscard]] auto read_entry(const std::filesystem::path& path, std::error_code& error) -> entry;

} // namespace arude::fs::detail
