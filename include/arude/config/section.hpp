///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The concepts a configuration section satisfies: section_c for any section,
/// upgradable_c for one that can be read from the version before it.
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

} // namespace arude::config
