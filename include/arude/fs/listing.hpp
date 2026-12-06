///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Directory trees as one scan saw them, and what can be done with them
/// without watching: arude::fs::listing_t, arude::fs::scan_error,
/// arude::fs::scan_result, and the functions scan(), diff() and
/// list_existing().
///
#pragma once

#include "arude/fs/change.hpp"
#include "arude/fs/entry.hpp"
#include "arude/fs/scan_root.hpp"

#include <filesystem>
#include <map>
#include <span>
#include <system_error>
#include <vector>

namespace arude::fs
{

///
/// Every entry of one or more trees, keyed by its path: the root's base and
/// the path relative to it, joined. The bases themselves are not entries.
/// Ordered, so a directory comes immediately before everything beneath it.
///
using listing_t = std::map<std::filesystem::path, entry>;

///
/// A directory a scan could not read.
///
struct scan_error final
{
  std::filesystem::path path; ///< The directory, as the listing spells paths; a root's base for the root.
  std::error_code error;      ///< Why it could not be read.

  ///
  /// Equal when both fields are.
  /// \return Whether the two are equal.
  ///
  auto operator==(const scan_error&) const -> bool = default;
};

///
/// What scan() returns.
///
struct scan_result final
{
  listing_t listing;              ///< Everything that could be read.
  std::vector<scan_error> errors; ///< Every directory that could not be, in no particular order.
};

///
/// Scans trees on the calling thread, one directory at a time, without
/// following symbolic links.
///
/// A directory that cannot be read is reported in the result's errors and
/// contributes nothing to the listing, but the scan carries on with the rest.
/// One that disappears while the scan runs is not an error, and neither is an
/// entry that disappears between being listed and being examined: both are
/// simply left out. A root's base is the exception, reported even when it is
/// not there.
///
/// \param roots The trees to scan. A root within another is scanned twice,
///        to no harm but the time it takes.
/// \return The listing of them all and the errors.
/// \throws std::bad_alloc If memory runs out, or whatever a filter throws.
///         Nothing else; a filesystem error is reported in the result.
///
[[nodiscard]] auto scan(std::span<const scan_root> roots) -> scan_result;

///
/// Scans one tree on the calling thread.
/// \param root The tree to scan.
/// \return The listing and the errors.
/// \throws What scan(std::span<const scan_root>) throws.
///
[[nodiscard]] auto scan(const scan_root& root) -> scan_result;

///
/// Compares two listings of the same trees, as git compares its index with the
/// working tree.
///
/// The changes come in an order that makes them replayable: applying each to
/// before, in order, gives after. Removals come first, deepest first; then
/// moves, then creations, shallowest first; then modifications.
///
/// An entry that is gone from one path and present at another with the same
/// file_id and type is a move rather than a removal and a creation. Ids that
/// are zero, or that more than one removed entry shares, are never matched.
/// An entry whose type changed is a removal and a creation, never a
/// modification.
///
/// \param before The earlier listing.
/// \param after The later listing.
/// \return The changes from before to after; empty if they are equal.
///
[[nodiscard]] auto diff(const listing_t& before, const listing_t& after) -> std::vector<change>;

///
/// Reports a listing as it stands: one change_kind::existing per entry, in
/// path order, which is what a watch reports for its first scan.
/// \param listing The listing.
/// \return The changes.
///
[[nodiscard]] auto list_existing(const listing_t& listing) -> std::vector<change>;

} // namespace arude::fs
