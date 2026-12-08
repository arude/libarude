///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::script::addon_version, an addon's version, and
/// addon_requirement, what one addon asks of another: an id and the versions
/// it accepts, as a manifest writes them in "libfoo >=1.0, <2.0".
///
#pragma once

#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace arude::script
{

///
/// An addon's version: major, minor and patch, compared in that order. A
/// manifest writes it as "1", "1.2" or "1.2.3", a part left out being 0.
///
struct addon_version final
{
  std::uint32_t major = 0; ///< Raised when the addon's exports change incompatibly.
  std::uint32_t minor = 0; ///< Raised when it adds what is compatible.
  std::uint32_t patch = 0; ///< Raised for fixes.

  ///
  /// Versions compare part by part, major first.
  ///
  auto operator<=>(const addon_version&) const -> std::strong_ordering = default;
};

///
/// Reads a version as a manifest writes it.
/// \param text One to three numbers separated by dots, as in "1.2.0".
/// \return The version, or nothing if the text is not one.
///
[[nodiscard]] auto parse_addon_version(std::string_view text) -> std::optional<addon_version>;

///
/// Writes a version with all three parts.
/// \param version The version.
/// \return The text, as in "1.2.0".
///
[[nodiscard]] auto to_string(const addon_version& version) -> std::string;

///
/// How a requirement compares an addon's version with the one it names.
///
enum class version_comparison : std::uint8_t
{
  equal,        ///< "=" or "==".
  less,         ///< "<".
  less_equal,   ///< "<=".
  greater,      ///< ">".
  greater_equal ///< ">=".
};

///
/// One condition on a version, such as ">=1.0".
///
struct version_constraint final
{
  version_comparison comparison = version_comparison::greater_equal; ///< How to compare.
  addon_version version;                                             ///< What to compare with.

  ///
  /// \param candidate A version.
  /// \return Whether it meets the condition.
  ///
  [[nodiscard]] auto accepts(const addon_version& candidate) const -> bool;
};

///
/// What one addon asks of another: its id, and the versions it accepts.
///
struct addon_requirement final
{
  std::string id;                              ///< The addon asked for.
  std::vector<version_constraint> constraints; ///< All must hold; none accepts every version.

  ///
  /// \param candidate A version of the addon asked for.
  /// \return Whether every constraint accepts it.
  ///
  [[nodiscard]] auto accepts(const addon_version& candidate) const -> bool;
};

///
/// Reads a requirement as a manifest writes it: an id, then any number of
/// constraints separated by commas, as in "libfoo >=1.0, <2.0".
/// \param text The requirement.
/// \return It, or nothing if the text is not one. The id is not checked
///         beyond being a single word.
///
[[nodiscard]] auto parse_addon_requirement(std::string_view text) -> std::optional<addon_requirement>;

///
/// Writes a requirement as a manifest would.
/// \param requirement The requirement.
/// \return The text, as in "libfoo >=1.0.0, <2.0.0".
///
[[nodiscard]] auto to_string(const addon_requirement& requirement) -> std::string;

} // namespace arude::script
