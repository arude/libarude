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
#include <memory>
#include <tuple>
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
/// Whether a type is an object a slot can track, and what it points to: false
/// for anything but a std::weak_ptr or a std::shared_ptr.
///
/// \tparam T The option's type, without cv or reference qualifiers.
///
template<typename T>
struct tracked_traits final
{
  ///
  /// Not a tracked object.
  ///
  static constexpr bool value = false;
};

///
/// A std::weak_ptr is tracked as it is.
///
/// \tparam T What it points to.
///
template<typename T>
struct tracked_traits<std::weak_ptr<T>> final
{
  ///
  /// A tracked object.
  ///
  static constexpr bool value = true;

  ///
  /// What it points to.
  ///
  using element_t = T;
};

///
/// A std::shared_ptr is tracked through a std::weak_ptr, so tracking does not
/// keep the object alive.
///
/// \tparam T What it points to.
///
template<typename T>
struct tracked_traits<std::shared_ptr<T>> final
{
  ///
  /// A tracked object.
  ///
  static constexpr bool value = true;

  ///
  /// What it points to.
  ///
  using element_t = T;
};

///
/// Whether T is an object a slot can track.
///
/// \tparam T The option's type.
///
template<typename T>
concept tracked_option_c = tracked_traits<std::remove_cvref_t<T>>::value;

///
/// Whether Options is a valid set of options for connect(): each one a group, a
/// placement or a tracked object, and at most one group and one placement.
///
/// \tparam Options The options given.
///
template<typename... Options>
concept connect_options_c = ((position_option_c<Options> || tracked_option_c<Options>) && ...) &&
                            option_count<group, Options...> <= 1 &&
                            option_count<placement, Options...> <= 1;

///
/// What the first tracked object among Options points to, as type; void if
/// none is tracked. Declared for the specialisations below.
///
/// \tparam Options The options given.
///
template<typename... Options>
struct first_tracked final
{
  ///
  /// None is tracked.
  ///
  using type_t = void;
};

///
/// The first option is tracked, so it is the one.
///
/// \tparam First The first option.
/// \tparam Rest The others.
///
template<typename First, typename... Rest>
  requires tracked_option_c<First>
struct first_tracked<First, Rest...> final
{
  ///
  /// What it points to.
  ///
  using type_t = typename tracked_traits<std::remove_cvref_t<First>>::element_t;
};

///
/// The first option is not tracked, so the answer is among the others.
///
/// \tparam First The first option.
/// \tparam Rest The others.
///
template<typename First, typename... Rest>
  requires(!tracked_option_c<First>)
struct first_tracked<First, Rest...> final
{
  ///
  /// What the first tracked one among the others points to, or void.
  ///
  using type_t = typename first_tracked<Rest...>::type_t;
};

///
/// What the first tracked object among Options points to, or void. A member
/// function connected as a slot is called on it.
///
/// \tparam Options The options given.
///
template<typename... Options>
using first_tracked_t = typename first_tracked<Options...>::type_t;

///
/// \param options The options given to connect().
/// \return The tracked objects among them, in order, each as a std::weak_ptr.
///
[[nodiscard]] auto tracked_of(const auto&... options) -> auto;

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
auto tracked_of(const auto&... options) -> auto
{
  // Without options the helper below would go unused, which GCC warns about
  // at every connect() that names none: the common case.
  if constexpr(sizeof...(options) == 0)
  {
    return std::tuple<>{};
  }
  else
  {
    const auto one = []<typename Option>(const Option& option) -> auto
    {
      if constexpr(tracked_option_c<Option>)
      {
        using element_t = tracked_traits<std::remove_cvref_t<Option>>::element_t;
        return std::tuple<std::weak_ptr<element_t>>{option};
      }
      else
      {
        return std::tuple<>{};
      }
    };
    return std::tuple_cat(one(options)...);
  }
}

///
///
constexpr auto position_of(const auto&... options) -> slot_position
{
  auto position = slot_position{};
  if constexpr(sizeof...(options) != 0)
  {
    // Inside the branch for the same reason as in tracked_of().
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
  }
  return position;
}

} // namespace arude::sigslot::detail
