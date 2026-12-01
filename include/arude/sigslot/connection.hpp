///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/sigslot/detail/connection_node.hpp"
#include "arude/sigslot/detail/node_ptr.hpp"

#include <utility>

namespace arude::sigslot
{

///
/// A handle to one connected slot, for disconnecting or blocking it later.
///
/// A connection refers to the slot, never to the signal, so it stays valid
/// whatever happens to the signal: moving it, destroying it, or emitting it
/// from another thread. Once the signal is gone the slot reads as
/// disconnected. Every operation is constant time.
///
/// One connection type serves every signal, whatever its signature or thread
/// policy, so connections to different signals can be kept together.
///
/// A connection is a shared handle, like std::shared_ptr. Copies refer to the
/// same slot, and disconnecting through one disconnects it for all. The
/// operations are const, because they change the slot and not the handle. Dropping the last copy
/// does not disconnect anything; arude::sigslot::scoped_connection does that.
///
/// \note On a multi_thread signal, every operation may be called from any
/// thread, as long as each connection object is used by one thread at a time,
/// as with std::shared_ptr. On a single_thread signal, a connection belongs to
/// the signal's thread.
///
class connection final
{
public: // Structors
  ///
  /// Default ctor, referring to no slot: connected() is false and every
  /// operation does nothing.
  ///
  connection() = default;

  ///
  /// Ctor referring to a slot. A signal's connect() is what calls this; there
  /// is no reason to call it elsewhere.
  ///
  /// \param node The slot.
  ///
  explicit connection(detail::node_ptr<detail::connection_node> node) noexcept;

public: // Operators
  ///
  /// Two connections are equal when they refer to the same slot, or to none.
  /// \return Whether they do.
  ///
  auto operator==(const connection&) const -> bool = default;

public: // Methods
  ///
  /// Disconnects the slot. No call passes its check once this has returned.
  /// A call that passed it before, on another thread, still runs, possibly
  /// after this returns: disconnecting does not wait for it. The slot's
  /// callable is destroyed once no call is running any more. An object the
  /// slot uses has to outlive such a call, which tracking it guarantees.
  ///
  /// \return true for the one call that disconnected the slot, through this or
  ///         any other copy; false if it was already disconnected, or this
  ///         connection refers to no slot.
  ///
  // NOLINTNEXTLINE(modernize-use-nodiscard): disconnecting for its own sake is the usual use.
  auto disconnect() const noexcept -> bool;

  ///
  /// \return Whether the slot is still connected. A blocked slot is.
  ///
  [[nodiscard]] auto connected() const -> bool;

  ///
  /// Adds a block. The slot is skipped by every emission while it has at least
  /// one, so blocks nest: each needs its own unblock().
  ///
  auto block() const -> void;

  ///
  /// Removes a block.
  /// \return Whether there was one to remove.
  ///
  // NOLINTNEXTLINE(modernize-use-nodiscard): unblocking for its own sake is the usual use.
  auto unblock() const noexcept -> bool;

  ///
  /// \return Whether the slot has at least one block.
  ///
  [[nodiscard]] auto blocked() const -> bool;

private: // Variables
  detail::node_ptr<detail::connection_node> node_;
};

///
///
inline connection::connection(detail::node_ptr<detail::connection_node> node) noexcept
  : node_{std::move(node)}
{
}

///
///
inline auto connection::disconnect() const noexcept -> bool
{
  return node_ && node_->disconnect();
}

///
///
inline auto connection::connected() const -> bool
{
  return node_ && node_->connected();
}

///
///
inline auto connection::block() const -> void
{
  if(node_)
  {
    node_->block();
  }
}

///
///
inline auto connection::unblock() const noexcept -> bool
{
  return node_ && node_->unblock();
}

///
///
inline auto connection::blocked() const -> bool
{
  return node_ && node_->blocked();
}

} // namespace arude::sigslot
