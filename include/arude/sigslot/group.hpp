///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Where a new slot goes in a signal's call order.
///
/// Slots are called group by group, in ascending order of group, and within a
/// group in the order they were placed: each new slot goes to the back of its
/// group unless it asks for the front. A slot that names no group is in group
/// zero, so a negative group runs before every ungrouped slot and a positive
/// one after.
///
/// \code{.cpp}
/// std::ignore = changed.connect(log_change);                                    // Group 0, at the back.
/// std::ignore = changed.connect(validate, arude::sigslot::group{-1});           // Before group 0.
/// std::ignore = changed.connect(refresh, arude::sigslot::group{1}, arude::sigslot::at_front);
/// \endcode
///
#pragma once

#include <compare>
#include <cstdint>

namespace arude::sigslot
{

///
/// The group a slot belongs to. Groups are called in ascending order.
///
class group final
{
public: // Structors
  ///
  /// Ctor naming the group.
  /// \param value The group's number; zero is where ungrouped slots go.
  ///
  constexpr explicit group(std::int32_t value) noexcept;

public: // Operators
  ///
  /// Groups compare by number.
  /// \return How the two numbers compare.
  ///
  constexpr auto operator<=>(const group&) const noexcept -> std::strong_ordering = default;

  ///
  /// Groups compare by number.
  /// \return Whether the two numbers are equal.
  ///
  constexpr auto operator==(const group&) const noexcept -> bool = default;

public: // Methods
  ///
  /// \return The group's number.
  ///
  [[nodiscard]] constexpr auto value() const noexcept -> std::int32_t;

private: // Variables
  std::int32_t value_ = 0;
};

///
/// Which end of its group a new slot goes to.
///
enum class placement : std::uint8_t
{
  ///
  /// After every slot already in the group. The default.
  ///
  back,

  ///
  /// Before every slot already in the group.
  ///
  front
};

///
/// A new slot goes after every slot already in its group. The default.
///
inline constexpr auto at_back = placement::back;

///
/// A new slot goes before every slot already in its group.
///
inline constexpr auto at_front = placement::front;

///
///
constexpr group::group(const std::int32_t value) noexcept
  : value_{value}
{
}

///
///
constexpr auto group::value() const noexcept -> std::int32_t
{
  return value_;
}

} // namespace arude::sigslot
