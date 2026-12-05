///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// What a comparison of two scans reports: arude::fs::change_kind and
/// arude::fs::change.
///
#pragma once

#include "arude/fs/entry.hpp"

#include <cstdint>
#include <filesystem>

namespace arude::fs
{

///
/// What happened to an entry.
///
enum class change_kind : std::uint8_t
{
  existing, ///< There when watching began; reported by the first scan only.
  created,  ///< Appeared since the last scan.
  removed,  ///< Gone since the last scan.
  modified, ///< Still there, with a different type, size, modification time or identity.
  moved     ///< Gone from one path and appeared at another, keeping its identity.
};

///
/// One change to one entry.
///
/// A moved directory is reported once for itself and once for every entry
/// beneath it, since each of them now has a different path. A move that also
/// changed what was moved, its size or its modification time, is reported as
/// a move and, later among the modifications, a modification at the new path.
///
struct change final
{
  change_kind kind = change_kind::existing; ///< What happened.
  std::filesystem::path path; ///< Where the entry is, as listing_t spells paths; for a removal, where it was.
  std::filesystem::path from; ///< For a move, where the entry was; empty otherwise. Possibly in another root.
  entry state = {};           ///< The entry as now scanned; for a removal, as last scanned.

  ///
  /// Equal when every field is.
  /// \return Whether the two are equal.
  ///
  auto operator==(const change&) const -> bool = default;
};

} // namespace arude::fs
