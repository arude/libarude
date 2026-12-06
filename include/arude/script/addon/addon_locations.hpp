///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Where addons are found and what is found there: addon_origin,
/// addon_location, discovered_addon, addon_problem and addon_discovery, and
/// discover_addons(), which reads the locations.
///
#pragma once

#include "arude/script/addon/addon_manifest.hpp"
#include "arude/script/context_options.hpp"
#include "arude/script/vfs_backend.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace arude::script
{

///
/// Where an addon was found, in rising priority: an addon replaces one with
/// the same id from an origin before it in this list.
///
enum class addon_origin : std::uint8_t
{
  bundled,    ///< Shipped with the application; never written to.
  user,       ///< The user's own folder, copies of bundled addons included.
  development ///< A folder given for development, such as on the command line.
};

///
/// A place addons are found: a folder holding one folder per addon, each
/// named after its addon's id and holding its addon.toml.
///
struct addon_location final
{
  addon_origin origin = addon_origin::user; ///< Its priority.
  std::shared_ptr<const vfs_backend> files; ///< Its files; never null.
};

///
/// An addon a location holds, with its manifest read and checked.
///
struct discovered_addon final
{
  addon_manifest manifest;                  ///< Its manifest.
  addon_origin origin = addon_origin::user; ///< Where it was found.
  std::shared_ptr<const vfs_backend> files; ///< Its own folder, which its addon: mount serves.
  bool trusted = false;                     ///< What the trust hook said; false without one.
  std::optional<addon_origin> replaces;     ///< The origin of the addon it replaced, if any.
};

///
/// A folder that was not a usable addon, and why. It still replaces an addon
/// of the same id from a lower origin, so a broken copy is reported rather
/// than quietly passed over for the original.
///
struct addon_problem final
{
  std::string id;                           ///< The folder's name; empty for a location that could not be listed.
  addon_origin origin = addon_origin::user; ///< Where it was found.
  std::string message;                      ///< What is wrong.
};

///
/// What discover_addons() found.
///
struct addon_discovery final
{
  std::vector<discovered_addon> addons; ///< By id.
  std::vector<addon_problem> problems;  ///< In the order found.
};

///
/// Says whether an addon is trusted, which grants its permissions without
/// asking. An application compares the addon's files with the hashes of
/// those it bundled, so that editing an addon never gains it rights.
///
using addon_trust_t = std::function<bool(const discovered_addon& addon)>;

///
/// Reads every location: each folder in one is an addon, named after its id.
/// An addon's manifest must be valid, its api level one the application
/// accepts, and its entry file there. An addon from a higher origin replaces
/// one with the same id from a lower one, even when it is broken itself; two
/// with the same id from the same origin are a problem. Folders whose names
/// start with "." are passed over, and so is a location that does not exist.
/// \param locations The locations, in any order.
/// \param application The application, whose api levels are accepted.
/// \param trust The trust hook; empty to trust none.
/// \return What was found.
///
[[nodiscard]] auto discover_addons(
  std::span<const addon_location> locations, const application_info& application, const addon_trust_t& trust = {})
  -> addon_discovery;

} // namespace arude::script
