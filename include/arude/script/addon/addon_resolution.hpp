///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Putting addons in load order: addon_failure, addon_resolution and
/// resolve_addons().
///
#pragma once

#include "arude/script/addon/addon_manifest.hpp"

#include <functional>
#include <span>
#include <string>
#include <vector>

namespace arude::script
{

///
/// An addon that cannot be loaded, and why.
///
struct addon_failure final
{
  std::string id;      ///< The addon.
  std::string message; ///< Why, as in "it needs libfoo >=1.0.0, which is missing".
};

///
/// What resolve_addons() decided.
///
struct addon_resolution final
{
  std::vector<std::string> order;      ///< The addons that can be loaded, in the order to load them.
  std::vector<addon_failure> failures; ///< The rest, by id.
};

///
/// Puts addons in load order, and fails those whose requirements cannot be
/// met:
///
/// - An addon fails if a dependency is missing or of a version it does not
///   accept, if an addon it conflicts with is there in a version the
///   conflict names, or if a dependency failed. Failure so spreads to
///   everything depending on a failed addon.
/// - An addon loads after its dependencies, after optional dependencies that
///   are there and accepted, after what it names in load_after and before
///   what it names in load_before. Those it names that are not there are
///   passed over.
/// - Every addon in a cycle of that order fails, and the cycle is named.
/// - Addons free to load at the same point load by id, so the order is the
///   same every time.
///
/// \param manifests The addons' manifests, whose ids are distinct.
/// \return The order, and the failures.
///
[[nodiscard]] auto resolve_addons(std::span<const std::reference_wrapper<const addon_manifest>> manifests)
  -> addon_resolution;

} // namespace arude::script
