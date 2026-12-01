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
#include "arude/sigslot/detail/connect_options.hpp"
#include "arude/sigslot/detail/connection_node.hpp"
#include "arude/sigslot/detail/node_ptr.hpp"
#include "arude/sigslot/detail/slot_node_base.hpp"
#include "arude/sigslot/thread_policy.hpp"

#include <concepts>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>

namespace arude::sigslot::detail
{

///
/// How a slot's callable is called.
///
enum class slot_kind : std::uint8_t
{
  ///
  /// With the signal's arguments.
  ///
  plain,

  ///
  /// With the slot's own connection first, then the signal's arguments.
  ///
  extended
};

///
/// Whether F can be called with Params and returns something convertible to
/// R, or anything if R is void.
///
/// \tparam R The signal's return type.
/// \tparam F The callable, as an lvalue.
/// \tparam Params What it is called with.
///
template<typename R, typename F, typename... Params>
concept invocable_returning_c =
  std::invocable<F, Params...> && (std::is_void_v<R> || std::convertible_to<std::invoke_result_t<F, Params...>, R>);

///
/// Whether F can be a slot of a signal R(Args...). \see slot_callable_c
///
/// \tparam F The callable's type.
/// \tparam Kind How it is called.
/// \tparam Object What the first tracked object points to, or void.
/// \tparam R The signal's return type.
/// \tparam Args The signal's parameter types.
/// \return Whether it can.
///
template<typename F, slot_kind Kind, typename Object, typename R, typename... Args>
consteval auto is_slot_callable() -> bool;

///
/// Whether F can be a slot of a signal R(Args...): stored by value from what
/// was passed, and called with Args&..., after a connection& for an extended
/// slot, and after the object for a member function, which is called on the
/// first tracked object, which must not be an array.
///
/// \tparam F The callable's type.
/// \tparam Kind How it is called.
/// \tparam Object What the first tracked object points to, or void.
/// \tparam R The signal's return type.
/// \tparam Args The signal's parameter types.
///
template<typename F, slot_kind Kind, typename Object, typename R, typename... Args>
concept slot_callable_c = is_slot_callable<F, Kind, Object, R, Args...>();

///
/// Declared for the specialisation below, which is the only definition.
///
/// \tparam Policy The signal's thread policy.
/// \tparam Signature The signal's signature, R(Args...).
/// \tparam Kind How the callable is called.
/// \tparam F The callable's type.
/// \tparam Tracked The types of the objects the slot tracks.
///
template<thread_policy_c Policy, typename Signature, slot_kind Kind, typename F, typename... Tracked>
class slot_node;

///
/// A slot together with its callable, held directly rather than in a function
/// wrapper: one allocation per connection, sized to the callable, and one
/// virtual call to reach it.
///
/// A slot can track objects through std::weak_ptr. Each call locks all of them
/// first and holds them until the call returns, so a tracked object cannot be
/// destroyed while its slot runs. If any has expired, the call is skipped and
/// the slot disconnected. Locking a std::weak_ptr is atomic whatever the
/// signal's thread policy, so tracking costs that much even on a single-thread
/// signal; a slot that tracks nothing pays nothing for it.
///
/// A member function pointer is called on the first tracked object, which is
/// locked for the call like any other.
///
/// An extended slot is called with a connection to itself ahead of the
/// signal's arguments. The connection is made for each call, which costs a
/// reference count taken and released; a plain slot pays nothing for it.
///
/// \tparam Policy The signal's thread policy.
/// \tparam R The return type of the signature.
/// \tparam Args The parameter types of the signature.
/// \tparam Kind How the callable is called.
/// \tparam F The callable's type, invocable with Args&..., or with
///         connection& and then Args&... for an extended slot.
/// \tparam Tracked The types of the objects the slot tracks.
///
template<thread_policy_c Policy, typename R, typename... Args, slot_kind Kind, typename F, typename... Tracked>
class slot_node<Policy, R(Args...), Kind, F, Tracked...> final : public slot_node_base<Policy, R(Args...)>
{
public: // Typedefs
  ///
  /// \see slot_node_base::result_t
  ///
  using result_t = slot_node_base<Policy, R(Args...)>::result_t;

public: // Structors
  ///
  /// Ctor building the callable in place.
  ///
  /// \tparam G The type the callable is built from.
  /// \param callable What the callable is built from.
  /// \param tracked The objects the slot tracks.
  ///
  template<typename G>
  explicit slot_node(G&& callable, std::weak_ptr<Tracked>... tracked);

private: // Methods
  ///
  /// \see slot_node_base::invoke
  ///
  auto invoke(result_t& result, Args&... args) -> bool override;

  ///
  /// \see slot_node_base::destroy_callable
  ///
  auto destroy_callable() noexcept -> void override;

private: // Variables
  std::optional<F> callable_;
  std::tuple<std::weak_ptr<Tracked>...> tracked_;
};

///
/// Allocates a connected slot.
/// The node starts with its live count of one, which it keeps until it is
/// disconnected, so the caller must see to it that it is: a node never
/// disconnected keeps its callable until the program ends.
///
/// \tparam Policy The signal's thread policy.
/// \tparam Signature The signal's signature, R(Args...).
/// \tparam Kind How the callable is called.
/// \tparam Tracked The types of the objects the slot tracks.
/// \param callable The callable, decayed and stored in the node.
/// \param tracked The objects the slot tracks.
/// \return A reference to the new node.
/// \throws std::bad_alloc, and whatever building the callable throws.
///
template<thread_policy_c Policy, typename Signature, slot_kind Kind = slot_kind::plain, typename... Tracked>
[[nodiscard]] auto make_slot_node(auto&& callable, std::weak_ptr<Tracked>... tracked)
  -> node_ptr<slot_node_base<Policy, Signature>>;

///
/// Allocates a connected slot from the options given to connect(), tracking
/// the tracked objects among them. \see make_slot_node
///
/// \tparam Policy The signal's thread policy.
/// \tparam Signature The signal's signature, R(Args...).
/// \tparam Kind How the callable is called.
/// \param callable The callable, decayed and stored in the node.
/// \param options The options given to connect().
/// \return A reference to the new node.
/// \throws std::bad_alloc, and whatever building the callable throws.
///
template<thread_policy_c Policy, typename Signature, slot_kind Kind>
[[nodiscard]] auto make_slot_node_from_options(auto&& callable, const auto&... options)
  -> node_ptr<slot_node_base<Policy, Signature>>;

///
///
template<typename F, slot_kind Kind, typename Object, typename R, typename... Args>
consteval auto is_slot_callable() -> bool
{
  using callable_t = std::decay_t<F>&;
  if constexpr(!std::constructible_from<std::decay_t<F>, F>)
  {
    // The callable is stored by value, so an lvalue of a move-only one has to
    // be refused here rather than inside the node.
    return false;
  }
  else if constexpr(std::is_member_function_pointer_v<std::decay_t<F>>)
  {
    // An array has no member function to call; a std::shared_ptr<T[]> can
    // still be tracked, just not be the object of one.
    if constexpr(std::is_void_v<Object> || std::is_array_v<Object>)
    {
      return false;
    }
    else if constexpr(Kind == slot_kind::extended)
    {
      return invocable_returning_c<R, callable_t, Object&, connection&, Args&...>;
    }
    else
    {
      return invocable_returning_c<R, callable_t, Object&, Args&...>;
    }
  }
  else if constexpr(Kind == slot_kind::extended)
  {
    return invocable_returning_c<R, callable_t, connection&, Args&...>;
  }
  else
  {
    return invocable_returning_c<R, callable_t, Args&...>;
  }
}

///
///
template<thread_policy_c Policy, typename R, typename... Args, slot_kind Kind, typename F, typename... Tracked>
template<typename G>
slot_node<Policy, R(Args...), Kind, F, Tracked...>::slot_node(G&& callable, std::weak_ptr<Tracked>... tracked)
  : callable_{std::in_place, std::forward<G>(callable)}
  , tracked_{std::move(tracked)...}
{
}

///
///
template<thread_policy_c Policy, typename R, typename... Args, slot_kind Kind, typename F, typename... Tracked>
auto slot_node<Policy, R(Args...), Kind, F, Tracked...>::invoke(result_t& result, Args&... args) -> bool
{
  // Held until the call returns, which is what keeps a tracked object alive
  // while its slot runs.
  const auto locked = std::apply([](const auto&... weak) -> auto { return std::tuple{weak.lock()...}; }, tracked_);
  // Expired means owning nothing, not pointing at nothing: an aliasing
  // std::shared_ptr that stores null still keeps its owner alive.
  const auto expired =
    std::apply([](const auto&... strong) -> bool { return ((strong.use_count() == 0) || ...); }, locked);
  if(expired)
  {
    this->disconnect();
    return false;
  }

  // The callable is engaged for as long as the live count is above zero, and
  // the caller holds a pin, so the dereferences below cannot find it empty.
  // NOLINTBEGIN(bugprone-unchecked-optional-access)
  const auto dispatch = [this, &result, &args...](auto&... prefix) -> bool
  {
    if constexpr(std::is_void_v<R>)
    {
      // A void signal ignores what its slots return, even a [[nodiscard]] type.
      using returned_t = std::invoke_result_t<F&, decltype(prefix)..., Args&...>;
      if constexpr(std::is_void_v<returned_t>)
      {
        std::invoke(*callable_, prefix..., args...);
      }
      else
      {
        std::ignore = std::invoke(*callable_, prefix..., args...);
      }
      result.emplace();
    }
    else
    {
      result.emplace(std::invoke(*callable_, prefix..., args...));
    }
    return true;
  };
  // NOLINTEND(bugprone-unchecked-optional-access)

  if constexpr(std::is_member_function_pointer_v<F>)
  {
    // A live object stored as null has no member function to call. The slot
    // is skipped rather than disconnected, since the owner is still alive.
    if(std::get<0>(locked) == nullptr)
    {
      return false;
    }
  }

  if constexpr(Kind == slot_kind::extended)
  {
    auto self = connection{node_ptr<connection_node>{this}};
    if constexpr(std::is_member_function_pointer_v<F>)
    {
      return dispatch(*std::get<0>(locked), self);
    }
    else
    {
      return dispatch(self);
    }
  }
  else if constexpr(std::is_member_function_pointer_v<F>)
  {
    return dispatch(*std::get<0>(locked));
  }
  else
  {
    return dispatch();
  }
}

///
///
template<thread_policy_c Policy, typename R, typename... Args, slot_kind Kind, typename F, typename... Tracked>
auto slot_node<Policy, R(Args...), Kind, F, Tracked...>::destroy_callable() noexcept -> void
{
  callable_.reset();
  tracked_ = {};
}

///
///
template<thread_policy_c Policy, typename Signature, slot_kind Kind, typename... Tracked>
auto make_slot_node(auto&& callable, std::weak_ptr<Tracked>... tracked) -> node_ptr<slot_node_base<Policy, Signature>>
{
  using node_t = slot_node<Policy, Signature, Kind, std::decay_t<decltype(callable)>, Tracked...>;

  // Released into the node's own live count, which frees it through
  // slot_node_base::release_ref() once nothing refers to it any more.
  auto node = std::make_unique<node_t>(std::forward<decltype(callable)>(callable), std::move(tracked)...);
  return node_ptr<slot_node_base<Policy, Signature>>{node.release()};
}

///
///
template<thread_policy_c Policy, typename Signature, slot_kind Kind>
auto make_slot_node_from_options(auto&& callable, const auto&... options) -> node_ptr<slot_node_base<Policy, Signature>>
{
  return std::apply(
    [&callable](auto&&... tracked) -> node_ptr<slot_node_base<Policy, Signature>>
    {
      return make_slot_node<Policy, Signature, Kind>(
        std::forward<decltype(callable)>(callable), std::forward<decltype(tracked)>(tracked)...);
    },
    tracked_of(options...));
}

} // namespace arude::sigslot::detail
