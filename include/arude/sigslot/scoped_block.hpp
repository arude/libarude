///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/sigslot/connection.hpp"

#include <utility>

namespace arude::sigslot
{

///
/// A block on a slot for the length of a scope.
///
/// \code{.cpp}
/// {
///   const auto quiet = arude::sigslot::scoped_block{connection};
///   model.value(42); // The slot behind connection is skipped.
/// }
/// \endcode
///
/// Blocks count, so scoped blocks on one slot nest, and the slot runs again
/// once the last is gone. Move-only, so each block is removed exactly once. It
/// may outlive the signal; removing the block then does nothing.
///
class scoped_block final
{
public: // Structors
  ///
  /// Default ctor, blocking nothing.
  ///
  scoped_block() = default;

  ///
  /// Ctor adding a block to the slot.
  /// \param blocked The slot to block until the end of the scope.
  ///
  explicit scoped_block(connection blocked);

  ///
  /// Not copyable: each block is removed exactly once.
  ///
  scoped_block(const scoped_block&) = delete;

  ///
  /// Move ctor, taking over the block and leaving other blocking nothing.
  /// \param other The scoped_block to move from.
  ///
  scoped_block(scoped_block&& other) noexcept;

  ///
  /// Dtor, removing the block.
  ///
  ~scoped_block();

public: // Operators
  ///
  /// Not copyable.
  ///
  auto operator=(const scoped_block&) -> scoped_block& = delete;

  ///
  /// Move operator, removing the block held and taking over other's. A
  /// self-move changes nothing.
  ///
  /// \param other The scoped_block to move from, left blocking nothing.
  /// \return This scoped_block.
  ///
  auto operator=(scoped_block&& other) noexcept -> scoped_block&;

public: // Methods
  ///
  /// Removes the block now rather than at the end of the scope.
  /// \return Whether there was a block to remove.
  ///
  auto unblock() noexcept -> bool;

private: // Variables
  connection blocked_;
};

///
///
inline scoped_block::scoped_block(connection blocked)
  : blocked_{std::move(blocked)}
{
  blocked_.block();
}

///
///
inline scoped_block::scoped_block(scoped_block&& other) noexcept
  : blocked_{std::exchange(other.blocked_, connection{})}
{
}

///
///
inline scoped_block::~scoped_block()
{
  unblock();
}

///
///
inline auto scoped_block::operator=(scoped_block&& other) noexcept -> scoped_block&
{
  if(this != &other)
  {
    unblock();
    blocked_ = std::exchange(other.blocked_, connection{});
  }
  return *this;
}

///
///
inline auto scoped_block::unblock() noexcept -> bool
{
  return std::exchange(blocked_, connection{}).unblock();
}

} // namespace arude::sigslot
