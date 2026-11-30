///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

namespace arude::sigslot::detail
{

///
/// What a connection can do to the slot it refers to, whatever the signal.
/// A connection names neither the signal's signature nor its thread policy, so
/// one connection type serves every signal; this interface is what makes that
/// possible. The cost is a virtual call per connection operation, which is
/// never on the emission path.
///
/// A node is reference counted. The references are held by node_ptr, never by
/// hand, and the last one released frees the node.
///
/// \note The dtor is protected and non-virtual: a node is freed through
/// slot_node_base, whose dtor is virtual, and never through this interface.
///
class connection_node
{
public: // Structors
  ///
  /// Not copyable: a node is shared through references, never duplicated.
  ///
  connection_node(const connection_node&) = delete;

  ///
  /// Not movable, for the same reason.
  ///
  connection_node(connection_node&&) = delete;

public: // Operators
  ///
  /// Not copyable.
  ///
  auto operator=(const connection_node&) -> connection_node& = delete;

  ///
  /// Not movable.
  ///
  auto operator=(connection_node&&) -> connection_node& = delete;

public: // Methods
  ///
  /// Takes a reference to the node.
  ///
  virtual auto add_ref() noexcept -> void = 0;

  ///
  /// Releases a reference to the node, freeing it with the last.
  ///
  virtual auto release_ref() noexcept -> void = 0;

  ///
  /// Disconnects the slot, destroying its callable once no call is in progress.
  /// \return true for the one call that disconnected it, false if it already was.
  ///
  virtual auto disconnect() noexcept -> bool = 0;

  ///
  /// \return Whether the slot is still connected; a blocked slot is.
  ///
  [[nodiscard]] virtual auto connected() const noexcept -> bool = 0;

  ///
  /// Adds a block. A slot is skipped while it has at least one.
  ///
  virtual auto block() noexcept -> void = 0;

  ///
  /// Removes a block.
  /// \return Whether there was one to remove.
  ///
  virtual auto unblock() noexcept -> bool = 0;

  ///
  /// \return Whether the slot has at least one block.
  ///
  [[nodiscard]] virtual auto blocked() const noexcept -> bool = 0;

protected: // Structors
  ///
  /// Default ctor, for a derived node.
  ///
  connection_node() = default;

  ///
  /// Default dtor, protected so that nothing deletes through this interface.
  ///
  ~connection_node() = default;
};

} // namespace arude::sigslot::detail
