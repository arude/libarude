///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/sigslot/detail/node_ptr.hpp"
#include "arude/sigslot/detail/slot_node_base.hpp"
#include "arude/sigslot/thread_policy.hpp"

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace arude::sigslot::detail
{

///
/// The slots of a signal, in call order, shared copy-on-write.
///
/// An emission takes a reference to the list and walks it without the
/// signal's lock, so a list that anyone besides the signal refers to is never
/// changed: connecting then builds a new list and the signal swaps it in. A
/// list only the signal refers to is changed in place, which is the common
/// case and costs no copy.
///
/// Reference counted with the policy's counter, like a slot, so a
/// single_thread signal takes no atomic operation to emit.
///
/// \tparam Policy The signal's thread policy.
/// \tparam Signature The signal's signature, R(Args...).
///
template<thread_policy_c Policy, typename Signature>
class slot_list final
{
public: // Typedefs
  ///
  /// One slot in the list.
  ///
  struct entry final
  {
    ///
    /// The slot.
    ///
    node_ptr<slot_node_base<Policy, Signature>> node;

    ///
    /// The slot's group. The list is sorted by it, ascending.
    ///
    std::int32_t group = 0;
  };

  ///
  /// The entries, in call order.
  ///
  using entries_t = std::vector<entry>;

public: // Structors
  ///
  /// Ctor taking the entries.
  /// \param entries The entries, in call order.
  ///
  explicit slot_list(entries_t entries) noexcept;

  ///
  /// Not copyable: a list is shared through references, and copied only by
  /// copying its entries into a new one.
  ///
  slot_list(const slot_list&) = delete;

  ///
  /// Not movable, for the same reason.
  ///
  slot_list(slot_list&&) = delete;

  ///
  /// Default dtor, releasing every entry's reference.
  ///
  ~slot_list() = default;

public: // Operators
  ///
  /// Not copyable.
  ///
  auto operator=(const slot_list&) -> slot_list& = delete;

  ///
  /// Not movable.
  ///
  auto operator=(slot_list&&) -> slot_list& = delete;

public: // Methods
  ///
  /// Allocates a list.
  /// \param entries The entries, in call order.
  /// \return A reference to the new list.
  /// \throws std::bad_alloc.
  ///
  [[nodiscard]] static auto make(entries_t entries) -> node_ptr<slot_list>;

  ///
  /// Takes a reference to the list.
  ///
  auto add_ref() noexcept -> void;

  ///
  /// Releases a reference to the list, freeing it with the last.
  ///
  auto release_ref() noexcept -> void;

  ///
  /// \return Whether exactly one reference is held. Only meaningful to the
  ///         holder of that reference, under the signal's lock: then nobody
  ///         else can take a new one, so the answer cannot go stale.
  ///
  [[nodiscard]] auto unique() const -> bool;

  ///
  /// \return The entries, in call order.
  ///
  [[nodiscard]] auto entries() const -> const entries_t&;

  ///
  /// \return The entries, in call order, for changing in place, which is only
  ///         allowed while unique() holds.
  ///
  [[nodiscard]] auto entries() -> entries_t&;

private: // Variables
  typename Policy::counter_t refs_{0};
  entries_t entries_;
};

///
///
template<thread_policy_c Policy, typename Signature>
slot_list<Policy, Signature>::slot_list(entries_t entries) noexcept
  : entries_{std::move(entries)}
{
}

///
///
template<thread_policy_c Policy, typename Signature>
auto slot_list<Policy, Signature>::make(entries_t entries) -> node_ptr<slot_list>
{
  // Released into the list's own reference count, which frees it through
  // release_ref() once nothing refers to it any more.
  auto list = std::make_unique<slot_list>(std::move(entries));
  return node_ptr<slot_list>{list.release()};
}

///
///
template<thread_policy_c Policy, typename Signature>
auto slot_list<Policy, Signature>::add_ref() noexcept -> void
{
  Policy::increment(refs_);
}

///
///
template<thread_policy_c Policy, typename Signature>
auto slot_list<Policy, Signature>::release_ref() noexcept -> void
{
  if(Policy::decrement(refs_) == 0)
  {
    // Adopted rather than deleted by hand: the list was allocated through a
    // std::unique_ptr in make(), and this is where it ends.
    const auto self = std::unique_ptr<slot_list>{this};
  }
}

///
///
template<thread_policy_c Policy, typename Signature>
auto slot_list<Policy, Signature>::unique() const -> bool
{
  return Policy::load(refs_) == 1;
}

///
///
template<thread_policy_c Policy, typename Signature>
auto slot_list<Policy, Signature>::entries() const -> const entries_t&
{
  return entries_;
}

///
///
template<thread_policy_c Policy, typename Signature>
auto slot_list<Policy, Signature>::entries() -> entries_t&
{
  return entries_;
}

} // namespace arude::sigslot::detail
