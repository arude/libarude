///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/sigslot/group.hpp"

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace arude::sigslot::detail
{

///
/// Whether T says where a slot goes: a group or a placement.
///
/// \tparam T The option's type.
///
template<typename T>
concept position_option_c =
  std::same_as<std::remove_cvref_t<T>, group> || std::same_as<std::remove_cvref_t<T>, placement>;

///
/// How many of Options are of type T.
///
/// \tparam T The type to count.
/// \tparam Options The options given.
///
template<typename T, typename... Options>
inline constexpr std::size_t option_count =
  (std::size_t{0} + ... + (std::same_as<std::remove_cvref_t<Options>, T> ? 1U : 0U));

///
/// Whether Options is a valid set of options for connect(): each one an option,
/// and at most one group and one placement.
///
/// \tparam Options The options given.
///
template<typename... Options>
concept connect_options_c = (position_option_c<Options> && ...) &&
                            option_count<group, Options...> <= 1 &&
                            option_count<placement, Options...> <= 1;

///
/// Where a slot goes, as the options said, or the defaults where they said
/// nothing.
///
struct slot_position final
{
  ///
  /// The group's number.
  ///
  std::int32_t group = 0;

  ///
  /// Which end of the group.
  ///
  placement where = placement::back;
};

///
/// \param options The options given to connect().
/// \return Where they say the slot goes.
///
[[nodiscard]] constexpr auto position_of(const auto&... options) -> slot_position;

///
///
constexpr auto position_of(const auto&... options) -> slot_position
{
  auto position = slot_position{};
  const auto apply = [&position](const auto& option) -> void
  {
    if constexpr(std::same_as<std::remove_cvref_t<decltype(option)>, group>)
    {
      position.group = option.value();
    }
    else if constexpr(std::same_as<std::remove_cvref_t<decltype(option)>, placement>)
    {
      position.where = option;
    }
  };
  (apply(options), ...);
  return position;
}

} // namespace arude::sigslot::detail
