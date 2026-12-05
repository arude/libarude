///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The concepts a configuration section satisfies: section_c for any section,
/// upgradable_c for one that can be read from the version before it,
/// downgradable_c for one that can also be written as that version, and
/// downgradable_to_c for a section that reaches a given older version that way.
///
/// A section is a plain aggregate that reflect-cpp can read and write, with a
/// version of its own:
///
///     struct network_v1
///     {
///       static constexpr auto version = std::uint32_t{1};
///       std::uint16_t port = 0;
///     };
///
///     struct network_v2
///     {
///       using previous_t = network_v1;
///       static constexpr auto version = std::uint32_t{2};
///       static auto upgrade(const network_v1& old) -> network_v2;
///
///       std::uint16_t port = 0;
///       std::string host;
///     };
///
/// A newer program can also write a section as an older one reads it, for
/// that older program's sake. Each step down names the conversion back:
///
///     static auto downgrade(const network_v2& value) -> network_v1;
///
/// The version is written into the section as a field named "version", so a
/// section must not have a data member of that name. Fields are required unless
/// they are std::optional; enums are written by name.
///
#pragma once

#include <concepts>
#include <cstdint>
#include <type_traits>

namespace arude::config
{

///
/// A type that can be stored as a section: an aggregate with a
/// `static constexpr std::uint32_t version`.
///
template<typename T>
concept section_c =
  std::is_aggregate_v<T> && std::default_initializable<T> && std::same_as<decltype(T::version), const std::uint32_t>;

///
/// A section that can be read from an older version: it names that version as
/// `previous_t` and converts from it with a static `upgrade`. The chain may be as
/// long as needed; each step names only the one before it.
///
template<typename T>
concept upgradable_c = section_c<T> &&
                       section_c<typename T::previous_t> &&
                       (T::previous_t::version < T::version) &&
                       requires(const typename T::previous_t& old) {
                         { T::upgrade(old) } -> std::same_as<T>;
                       };

///
/// A section that can also be written as the version before it: it is
/// upgradable_c, and converts back to `previous_t` with a static `downgrade`.
/// A downgrade may lose what the older version has no field for; reading the
/// section back upgrades it, with whatever upgrade() fills in for that.
///
template<typename T>
concept downgradable_c = upgradable_c<T> && requires(const T& value) {
  { T::downgrade(value) } -> std::same_as<typename T::previous_t>;
};

namespace detail
{

///
/// \tparam T The section type to start from.
/// \tparam Target The section type to reach.
/// \return Whether Target is T, or is reached from T by downgrade() steps.
///
template<section_c T, section_c Target>
[[nodiscard]] consteval auto downgrades_to() -> bool
{
  if constexpr(std::same_as<T, Target>)
  {
    return true;
  }
  else if constexpr(downgradable_c<T>)
  {
    return downgrades_to<typename T::previous_t, Target>();
  }
  else
  {
    return false;
  }
}

} // namespace detail

///
/// A section that can be written as Target: Target is T itself, or a version
/// before it in T's chain with every step from T down to it downgradable_c.
///
template<typename T, typename Target>
concept downgradable_to_c = section_c<T> && section_c<Target> && detail::downgrades_to<T, Target>();

} // namespace arude::config
