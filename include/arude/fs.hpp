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
/// Umbrella header for libarude's filesystem support.
///
/// ```cpp
/// auto media = arude::fs::watch<>{std::array{arude::fs::scan_root{"/srv/media", {"*.part"}}}};
/// const auto connection = arude::sigslot::scoped_connection{media.sigs().on_changes.connect(
///   [](const std::span<const arude::fs::change> changes) -> void { catalogue(changes); })};
/// media.start(); // Lists what is there, then reports what changes.
/// ```
///
/// - arude/fs/watch.hpp: a watch on directory trees, told of changes by the
///   operating system where it can be, scanning on an injected source of
///   schedulers, and announcing changes through signals.
/// - arude/fs/scan_root.hpp: one directory to scan, with what to leave out.
/// - arude/fs/listing.hpp: trees as one scan saw them, scanned on the calling
///   thread, and two listings compared.
/// - arude/fs/change.hpp: what a comparison reports.
/// - arude/fs/entry.hpp: what a scan records about each entry.
///
/// \note The arude module carries all of this.
///

// IWYU pragma: begin_exports
#include "arude/fs/change.hpp"
#include "arude/fs/entry.hpp"
#include "arude/fs/listing.hpp"
#include "arude/fs/scan_root.hpp"
#include "arude/fs/watch.hpp"
// IWYU pragma: end_exports

///
/// Filesystem support: arude::fs::watch and what goes with it.
///
namespace arude::fs
{

}
