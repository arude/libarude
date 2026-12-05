///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/net/com_io.hpp"

#include <asio/execution/context.hpp>
#include <asio/execution_context.hpp>
#include <asio/query.hpp>

#include <algorithm>
#include <memory>
#include <vector>

namespace arude::net::detail
{

///
/// Something that keeps handlers waiting on execution contexts, and drops a
/// context's handlers when it shuts down.
///
template<typename T>
concept abandons_c = requires(T& owner, const asio::execution_context& context) { owner.abandon(context); };

///
/// Has an object told when an execution context it keeps handlers of shuts down.
///
/// Asio requires that destroying a context destroys every handler still
/// waiting on it. A socket's waiting operations belong to the context's
/// reactor and go with it; a transport that keeps its own, as memory_io and
/// threaded_io do, has to drop them itself. Without that, a handler that keeps
/// its owner alive, as com_prot's do, would keep the transport alive in turn,
/// and neither would ever be freed; and a worker thread would post to a
/// context that no longer exists.
///
/// Holds the contexts its owner registered with. Not thread-safe: the owner
/// calls it under its own lock.
///
class shutdown_hooks final
{
public: // Methods
  ///
  /// Registers the owner with the context of an executor, once per context.
  /// The owner's abandon() is then called, from the thread shutting the context
  /// down, if the owner still exists.
  ///
  /// \tparam T The owner's type.
  /// \param executor An executor of the context.
  /// \param owner The owner.
  /// \return The context, to tag the waiting operation with.
  ///
  template<abandons_c T>
  auto enlist(const com_io::executor_type& executor, const std::shared_ptr<T>& owner) -> asio::execution_context*;

  ///
  /// Forgets a context, so that a later one at the same address registers afresh.
  /// The owner calls it from abandon().
  /// \param context The context shutting down.
  ///
  auto forget(const asio::execution_context& context) -> void;

private: // Typedefs
  ///
  /// The owner's abandon(), its type erased.
  ///
  using abandon_fn_t = void (*)(void* owner, const asio::execution_context& context);

private: // Methods
  ///
  /// Adds an owner to the context's service.
  /// \param context The context.
  /// \param owner The owner, its type erased.
  /// \param abandon Calls the owner's abandon().
  ///
  static auto enlist_erased(asio::execution_context& context, std::weak_ptr<void> owner, abandon_fn_t abandon) -> void;

private: // Variables
  std::vector<asio::execution_context*> contexts_;
};

///
///
template<abandons_c T>
auto shutdown_hooks::enlist(const com_io::executor_type& executor, const std::shared_ptr<T>& owner)
  -> asio::execution_context*
{
  auto& context = asio::query(executor, asio::execution::context);
  if(std::ranges::find(contexts_, &context) == contexts_.end())
  {
    contexts_.push_back(&context);
    enlist_erased(
      context,
      std::weak_ptr<void>{owner},
      [](void* const erased, const asio::execution_context& shutting_down) -> void
      { static_cast<T*>(erased)->abandon(shutting_down); });
  }
  return &context;
}

} // namespace arude::net::detail
