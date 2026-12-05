///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::net::detail::shutdown_hooks, and the execution context service
/// behind it.
///

#include "arude/net/detail/shutdown_hooks.hpp"

#include <asio/execution_context.hpp>

#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace arude::net::detail
{

namespace
{

///
/// Tells the owners registered with a context when it shuts down.
///
class shutdown_service final : public asio::execution_context::service
{
public: // Typedefs
  ///
  /// The owner's abandon(), its type erased.
  ///
  using abandon_fn_t = void (*)(void* owner, const asio::execution_context& context);

public: // Constants
  ///
  /// The key Asio's service registry finds this service by.
  ///
  // Asio's registry keys on a static member by this name, and constructing it cannot throw.
  // NOLINTNEXTLINE(readability-identifier-naming,fuchsia-statically-constructed-objects,cert-err58-cpp)
  static inline auto id = asio::execution_context::id{};

public: // Structors
  ///
  /// Registers with a context.
  /// \param context The context.
  ///
  explicit shutdown_service(asio::execution_context& context);

public: // Methods
  ///
  /// Remembers an owner.
  /// \param owner The owner, its type erased.
  /// \param abandon Calls the owner's abandon().
  ///
  auto add(std::weak_ptr<void> owner, abandon_fn_t abandon) -> void;

private: // Typedefs
  struct entry final
  {
    std::weak_ptr<void> owner;
    abandon_fn_t abandon = nullptr;
  };

private: // Overrides
  ///
  /// Tells every remembered owner that still exists.
  ///
  auto shutdown() -> void override;

private: // Variables
  std::mutex mutex_;
  std::vector<entry> entries_;
};

///
///
shutdown_service::shutdown_service(asio::execution_context& context)
  : asio::execution_context::service{context}
{
}

///
///
auto shutdown_service::add(std::weak_ptr<void> owner, const abandon_fn_t abandon) -> void
{
  const auto lock = std::scoped_lock{mutex_};
  std::erase_if(entries_, [](const entry& known) -> bool { return known.owner.expired(); });
  entries_.push_back(entry{.owner = std::move(owner), .abandon = abandon});
}

///
///
auto shutdown_service::shutdown() -> void
{
  auto entries = std::vector<entry>{};
  {
    const auto lock = std::scoped_lock{mutex_};
    entries.swap(entries_);
  }
  for(const auto& known : entries)
  {
    if(const auto owner = known.owner.lock())
    {
      known.abandon(owner.get(), context());
    }
  }
}

} // namespace

///
///
auto shutdown_hooks::forget(const asio::execution_context& context) -> void
{
  std::erase(contexts_, &context);
}

///
///
auto shutdown_hooks::enlist_erased(
  asio::execution_context& context, std::weak_ptr<void> owner, const abandon_fn_t abandon) -> void
{
  asio::use_service<shutdown_service>(context).add(std::move(owner), abandon);
}

} // namespace arude::net::detail
