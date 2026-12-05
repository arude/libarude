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
/// Umbrella header for libarude's configuration support.
///
/// Include this one rather than the headers below. A configuration file is an
/// arude::config::document: one TOML, JSON or XML file made of independent
/// sections, each a plain aggregate reflected by reflect-cpp, each with a
/// version of its own. A program reads and writes only the sections it knows,
/// and every other section, and the comments, stay as they are:
///
/// ```cpp
/// auto file = arude::config::document::load("app.toml", arude::config::if_missing::create);
/// auto network = file.get_or_default<network_v2>("network"); // Upgrades an older version.
/// network.port = 8080;
/// file.set("network", network); // Only the network section changes.
/// file.save("app.toml");        // A temporary file, then renamed over the old one.
/// ```
///
/// A section type states its version as static constexpr std::uint32_t
/// version; see arude/config/section.hpp for the concepts, and for how a type
/// names the version before it so that an older section is upgraded on read.
///
/// The parsed file is held in toml11, JsonCpp or pugixml, which is what keeps
/// the comments. None of those three is visible in a header.
///

// IWYU pragma: begin_exports
#include "arude/config/config_error.hpp"
#include "arude/config/document.hpp"
#include "arude/config/section.hpp"
// IWYU pragma: end_exports

///
/// Configuration documents and the sections in them.
/// Documented here so Doxygen produces a namespace index; without it the API
/// is only reachable through the per-file pages.
///
namespace arude::config
{

}
