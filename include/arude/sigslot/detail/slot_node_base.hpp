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
#include "arude/sigslot/thread_policy.hpp"
#include "arude/sigslot/void_result.hpp"

#include <memory>
#include <optional>
#include <type_traits>

namespace arude::sigslot::detail
{

///
/// Declared for the specialisation below, which is the only definition.
///
/// \tparam Policy The signal's thread policy.
/// \tparam Signature The signal's signature, R(Args...).
///
template<thread_policy_c Policy, typename Signature>
class slot_node_base;

///
/// A connected slot, as the signal and its connections see it: everything about
/// it except the type of the callable.
///
/// Its lifetime is kept by two counts, both of the policy's counter type:
///
/// - live is one while the slot is connected, plus one for every call in
///   progress. When it reaches zero the callable is destroyed, which releases
///   whatever it captured. So disconnecting releases the captures at once,
///   unless a call is still running, in which case the last call to return
///   does.
/// - refs counts the slot lists and connections referring to the node, plus
///   one while live is not zero. When it reaches zero the node is freed.
///
/// That arrangement, rather than two independent counts, is what keeps the
/// node from being freed twice or never: whichever count reaches zero first
/// still holds a reference in the other.
///
/// A call first pins the slot, by taking a live count unless it is already
/// zero, and only then checks that the slot is connected and unblocked. Pinning
/// first is what makes the guarantee hold: once disconnect() has returned, no
/// new call passes its check. A call that had passed its check by then still
/// runs.
///
/// \tparam Policy The signal's thread policy, which supplies the counters.
/// \tparam R The return type of the signature.
/// \tparam Args The parameter types of the signature.
///
template<thread_policy_c Policy, typename R, typename... Args>
class slot_node_base<Policy, R(Args...)> : public connection_node
{
public: // Typedefs
  ///
  /// What one call yields: R, or void_result for a void signature.
  ///
  using value_t = std::conditional_t<std::is_void_v<R>, void_result, R>;

  ///
  /// Where a call puts what it yields. Left empty by a call that was skipped.
  ///
  using result_t = std::optional<value_t>;

public: // Structors
  ///
  /// Dtor. Public and virtual, because the last reference frees the node
  /// through this base.
  ///
  virtual ~slot_node_base() = default;

  ///
  /// Not copyable, as no node is.
  ///
  slot_node_base(const slot_node_base&) = delete;

  ///
  /// Not movable, as no node is.
  ///
  slot_node_base(slot_node_base&&) = delete;

public: // Operators
  ///
  /// Not copyable.
  ///
  auto operator=(const slot_node_base&) -> slot_node_base& = delete;

  ///
  /// Not movable.
  ///
  auto operator=(slot_node_base&&) -> slot_node_base& = delete;

public: // Methods
  // Every override below is valid for every instantiation, so whether a
  // compiler instantiates them with the vtable or only when called makes no
  // difference.
  // NOLINTBEGIN(portability-template-virtual-member-function)

  ///
  /// \see connection_node::add_ref
  ///
  auto add_ref() noexcept -> void final;

  ///
  /// \see connection_node::release_ref
  ///
  auto release_ref() noexcept -> void final;

  ///
  /// \see connection_node::disconnect
  ///
  auto disconnect() noexcept -> bool final;

  ///
  /// The first half of disconnect(): no call passes its check after this, but
  /// the callable is left alone. A signal disconnecting all its slots closes
  /// every one before releasing any, so that a callable's destructor cannot
  /// run while a later slot of the same signal can still be called.
  ///
  /// \return true for the one call that closed the slot, by this or by
  ///         disconnect(); false if it already was.
  ///
  auto close() noexcept -> bool;

  ///
  /// The second half of disconnect(): releases the live count the connection
  /// held, destroying the callable unless a call is still running. Does
  /// nothing unless the slot is closed, and nothing the second time.
  ///
  auto release() noexcept -> void;

  ///
  /// \see connection_node::connected
  ///
  [[nodiscard]] auto connected() const noexcept -> bool final;

  ///
  /// \see connection_node::block
  ///
  auto block() noexcept -> void final;

  ///
  /// \see connection_node::unblock
  ///
  auto unblock() noexcept -> bool final;

  ///
  /// \see connection_node::blocked
  ///
  [[nodiscard]] auto blocked() const noexcept -> bool final;

  // NOLINTEND(portability-template-virtual-member-function)

  ///
  /// Calls the slot, unless it is disconnected, blocked, or tracks an object
  /// that has expired, in which case it is skipped and disconnected if it was
  /// the tracking.
  ///
  /// \param result Receives what the call yields; left alone if it is skipped.
  /// \param args The signal's arguments, passed on as lvalues, so that every
  ///        slot of an emission sees the same values.
  /// \return Whether the slot was called.
  /// \throws Whatever the slot throws. The pin is released all the same.
  ///
  [[nodiscard]] auto call(result_t& result, Args&... args) -> bool;

protected: // Structors
  ///
  /// Default ctor, for a derived node: connected, with one live count and the
  /// one reference that the live count holds.
  ///
  slot_node_base() = default;

private: // Methods
  ///
  /// Invokes the callable. Only ever called while a pin is held.
  ///
  /// \param result Receives what the call yields.
  /// \param args The signal's arguments.
  /// \return false if a tracked object had expired and nothing was called.
  ///
  // NOLINTNEXTLINE(portability-template-virtual-member-function): pure, so there is no body to instantiate.
  virtual auto invoke(result_t& result, Args&... args) -> bool = 0;

  ///
  /// Destroys the callable and anything else the slot keeps alive. Called once,
  /// when the live count reaches zero.
  ///
  // NOLINTNEXTLINE(portability-template-virtual-member-function): pure, so there is no body to instantiate.
  virtual auto destroy_callable() noexcept -> void = 0;

  ///
  /// Releases a live count, destroying the callable with the last.
  ///
  auto release_live() noexcept -> void;

private: // Variables
  typename Policy::counter_t refs_{1};
  typename Policy::counter_t live_{1};
  typename Policy::counter_t connected_{1};
  typename Policy::counter_t connection_live_{1};
  typename Policy::counter_t blocks_{0};
};

///
///
template<thread_policy_c Policy, typename R, typename... Args>
auto slot_node_base<Policy, R(Args...)>::add_ref() noexcept -> void
{
  Policy::increment(refs_);
}

///
///
template<thread_policy_c Policy, typename R, typename... Args>
auto slot_node_base<Policy, R(Args...)>::release_ref() noexcept -> void
{
  if(Policy::decrement(refs_) == 0)
  {
    // Adopted rather than deleted by hand: the node was allocated through a
    // std::unique_ptr in make_slot_node(), and this is where it ends.
    const auto self = std::unique_ptr<slot_node_base>{this};
  }
}

///
///
template<thread_policy_c Policy, typename R, typename... Args>
auto slot_node_base<Policy, R(Args...)>::disconnect() noexcept -> bool
{
  const auto closed = close();
  release();
  return closed;
}

///
///
template<thread_policy_c Policy, typename R, typename... Args>
auto slot_node_base<Policy, R(Args...)>::close() noexcept -> bool
{
  return Policy::exchange(connected_, 0) != 0;
}

///
///
template<thread_policy_c Policy, typename R, typename... Args>
auto slot_node_base<Policy, R(Args...)>::release() noexcept -> void
{
  // Whoever closed the slot, the live count it held is released once, and only
  // after it is closed, so no call can pass its check with the callable gone.
  if(!connected() && Policy::exchange(connection_live_, 0) != 0)
  {
    release_live();
  }
}

///
///
template<thread_policy_c Policy, typename R, typename... Args>
auto slot_node_base<Policy, R(Args...)>::connected() const noexcept -> bool
{
  return Policy::load(connected_) != 0;
}

///
///
template<thread_policy_c Policy, typename R, typename... Args>
auto slot_node_base<Policy, R(Args...)>::block() noexcept -> void
{
  Policy::increment(blocks_);
}

///
///
template<thread_policy_c Policy, typename R, typename... Args>
auto slot_node_base<Policy, R(Args...)>::unblock() noexcept -> bool
{
  return Policy::decrement_if_nonzero(blocks_);
}

///
///
template<thread_policy_c Policy, typename R, typename... Args>
auto slot_node_base<Policy, R(Args...)>::blocked() const noexcept -> bool
{
  return Policy::load(blocks_) != 0;
}

///
///
template<thread_policy_c Policy, typename R, typename... Args>
auto slot_node_base<Policy, R(Args...)>::call(result_t& result, Args&... args) -> bool
{
  if(!Policy::increment_if_nonzero(live_))
  {
    return false;
  }

  // Released however the call ends, a throwing slot included.
  class pin final
  {
  public:
    explicit pin(slot_node_base& node) noexcept
      : node_{node}
    {
    }

    pin(const pin&) = delete;
    pin(pin&&) = delete;
    ~pin() { node_.release_live(); }
    auto operator=(const pin&) -> pin& = delete;
    auto operator=(pin&&) -> pin& = delete;

  private:
    slot_node_base& node_;
  };
  const auto guard = pin{*this};

  if(!connected() || blocked())
  {
    return false;
  }
  return invoke(result, args...);
}

///
///
template<thread_policy_c Policy, typename R, typename... Args>
auto slot_node_base<Policy, R(Args...)>::release_live() noexcept -> void
{
  if(Policy::decrement(live_) == 0)
  {
    destroy_callable();
    release_ref();
  }
}

} // namespace arude::sigslot::detail
