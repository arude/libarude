///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The process-wide context behind arude/exec/exec.hpp.
///
/// The global state is one object reached through a function-local static.
/// Two mutexes guard it: one serialises start() and shutdown() against each
/// other for as long as either takes, the other guards only the pointer to the
/// context, so that scheduler() and scope_token() keep answering while a
/// shutdown waits for work that may itself be asking for a scheduler.
///

#include "arude/exec/exec.hpp"
#include "arude/exception.hpp"
#include "arude/exec/context.hpp"
#include "arude/exec/pool_scheduler.hpp"
#include "arude/exec/priority.hpp"
#include "arude/exec/thread_pool.hpp"

#include <stdexec/execution.hpp>

#include <algorithm>
#include <cstddef>
#include <memory>
#include <mutex>
#include <source_location>
#include <utility>

namespace arude::exec
{

namespace
{

///
/// The process-wide context and what is known about its lifetime.
///
class global_state final
{
public:
  global_state() = default;

  ///
  /// Shuts the context down if the process exits with it still running.
  ///
  ~global_state() noexcept;

  global_state(const global_state&) = delete;
  global_state(global_state&&) = delete;
  auto operator=(const global_state&) -> global_state& = delete;
  auto operator=(global_state&&) -> global_state& = delete;

  ///
  /// \see arude::exec::start()
  ///
  auto start(std::size_t thread_count, std::source_location location) -> void;

  ///
  /// \see arude::exec::shutdown()
  ///
  auto shutdown(shutdown_kind kind, std::source_location location) -> void;

  ///
  /// \see arude::exec::scheduler()
  ///
  [[nodiscard]] auto scheduler(priority prio, std::source_location location) -> pool_scheduler;

  ///
  /// \see arude::exec::scope_token()
  ///
  [[nodiscard]] auto scope_token(std::source_location location) -> stdexec::counting_scope::token;

  ///
  /// \see arude::exec::is_running()
  ///
  [[nodiscard]] auto is_running() -> bool;

private:
  ///
  /// Shuts the context down, once the caller holds lifecycle_mutex_ and has
  /// checked that it may.
  ///
  auto stop() noexcept -> void;

  ///
  /// The running context, for a caller holding context_mutex_.
  /// \param location The call site a failure reports.
  /// \return The context.
  /// \throws arude::exception If none is running.
  ///
  [[nodiscard]] auto running(std::source_location location) const -> context&;

  std::mutex lifecycle_mutex_;
  bool final_ = false;

  std::mutex context_mutex_;
  std::unique_ptr<context> context_;

  // The pool being torn down, from the moment its context is taken out of
  // context_ until it has joined its threads. Its workers are still running
  // their last tasks then, and one asking for a shutdown has to be refused
  // like any other worker, or it waits on lifecycle_mutex_ for the teardown
  // that is waiting for it. Only ever compared, never called through: the
  // pool is being destroyed.
  const thread_pool* stopping_ = nullptr;
};

///
///
global_state::~global_state() noexcept
{
  const auto lock = std::scoped_lock{lifecycle_mutex_};
  stop();
}

///
///
auto global_state::start(const std::size_t thread_count, const std::source_location location) -> void
{
  const auto lock = std::scoped_lock{lifecycle_mutex_};
  if(final_)
  {
    throw exception<void>{"arude: exec::start(): the context was shut down for good.", location};
  }
  if(is_running())
  {
    throw exception<void>{"arude: exec::start(): the context is already running.", location};
  }
  auto started = std::make_unique<context>(std::max(thread_count, std::size_t{1}), location);
  const auto context_lock = std::scoped_lock{context_mutex_};
  context_ = std::move(started);
}

///
///
auto global_state::shutdown(const shutdown_kind kind, const std::source_location location) -> void
{
  // Checked before anything else, and without waiting for the lifecycle
  // mutex: a shutdown already in progress on another thread is waiting for
  // this very thread's work, and would never let go of it.
  {
    const auto context_lock = std::scoped_lock{context_mutex_};
    const auto* const caller = thread_pool::current();
    if(caller != nullptr && (caller == stopping_ || (context_ != nullptr && caller == &context_->pool())))
    {
      throw exception<void>{"arude: exec::shutdown(): called from one of the context's own threads.", location};
    }
  }

  const auto lock = std::scoped_lock{lifecycle_mutex_};
  if(kind == shutdown_kind::final)
  {
    final_ = true;
  }
  stop();
}

///
///
auto global_state::scheduler(const priority prio, const std::source_location location) -> pool_scheduler
{
  const auto lock = std::scoped_lock{context_mutex_};
  return running(location).scheduler(prio);
}

///
///
auto global_state::scope_token(const std::source_location location) -> stdexec::counting_scope::token
{
  const auto lock = std::scoped_lock{context_mutex_};
  return running(location).scope_token();
}

///
///
auto global_state::is_running() -> bool
{
  const auto lock = std::scoped_lock{context_mutex_};
  return context_ != nullptr;
}

///
///
auto global_state::stop() noexcept -> void
{
  auto* const ctx = [this]() -> context*
  {
    const auto context_lock = std::scoped_lock{context_mutex_};
    return context_.get();
  }();
  if(ctx == nullptr)
  {
    return;
  }

  // Joined while still published, so that running work can still reach the
  // context; only then taken out and destroyed, which stops the pool.
  ctx->shutdown();
  auto stopped = std::unique_ptr<context>{};
  {
    const auto context_lock = std::scoped_lock{context_mutex_};
    stopped = std::move(context_);
    stopping_ = &stopped->pool();
  }
  // Destroyed outside the lock: the pool's dtor joins its threads, and their
  // last tasks may still be asking for a scheduler or for a shutdown.
  stopped = nullptr;
  const auto context_lock = std::scoped_lock{context_mutex_};
  stopping_ = nullptr;
}

///
///
auto global_state::running(const std::source_location location) const -> context&
{
  if(context_ == nullptr)
  {
    throw exception<void>{"arude: exec: the context is not running; call arude::exec::start() first.", location};
  }
  return *context_;
}

///
/// The one global_state of the process.
/// \return The state, built on first use.
///
auto state() -> global_state&
{
  static auto instance = global_state{};
  return instance;
}

} // namespace

///
///
auto start(const std::size_t thread_count, const std::source_location location) -> void
{
  state().start(thread_count, location);
}

///
///
auto shutdown(const shutdown_kind kind, const std::source_location location) -> void
{
  state().shutdown(kind, location);
}

///
///
auto scheduler(const priority prio, const std::source_location location) -> pool_scheduler
{
  return state().scheduler(prio, location);
}

///
///
auto scope_token(const std::source_location location) -> stdexec::counting_scope::token
{
  return state().scope_token(location);
}

///
///
auto is_running() -> bool
{
  return state().is_running();
}

} // namespace arude::exec
