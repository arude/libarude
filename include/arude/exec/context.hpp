///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/exec/pool_scheduler.hpp"
#include "arude/exec/priority.hpp"
#include "arude/exec/thread_pool.hpp"

#include <stdexec/execution.hpp>

#include <cstddef>
#include <mutex>
#include <source_location>

namespace arude::exec
{

///
/// A thread pool together with a scope that anybody may spawn work into.
///
/// This is what the global entry point in arude/exec/exec.hpp holds one of,
/// and it can be used on its own where a component wants a pool of its own:
///
/// \code{.cpp}
/// auto context = arude::exec::context{4};
/// stdexec::spawn(stdexec::schedule(context.scheduler(arude::exec::priority::low))
///                  | stdexec::then([]() noexcept { do_work(); }),
///                context.scope_token());
/// context.shutdown(); // Stops what has not run yet, and waits for the rest.
/// \endcode
///
/// The scope's stop can only be requested through shutdown(), which is why the
/// scope itself is not handed out, only its token.
///
class context final
{
public: // Structors
  ///
  /// Ctor, which starts the pool.
  /// \param thread_count The number of threads, at least 1.
  /// \param location The call site a failure reports. Left to its default.
  /// \throws arude::exception If thread_count is 0.
  /// \throws std::system_error If a thread cannot be started.
  ///
  explicit context(std::size_t thread_count, std::source_location location = std::source_location::current());

  ///
  /// Dtor, which shuts down as shutdown() does if that has not happened, and
  /// then stops the pool. Must not be called from one of the pool's threads.
  ///
  ~context() noexcept;

  ///
  /// The scope's token and the pool's schedulers point into the context, so it
  /// is not copied.
  ///
  context(const context&) = delete;

  ///
  /// \see context(const context&)
  ///
  context(context&&) = delete;

public: // Operators
  ///
  /// \see context(const context&)
  ///
  auto operator=(const context&) -> context& = delete;

  ///
  /// \see context(const context&)
  ///
  auto operator=(context&&) -> context& = delete;

public: // Methods
  ///
  /// A scheduler that queues on the context's pool.
  /// \param prio The priority to queue at.
  /// \return The scheduler, valid as long as the context is.
  ///
  [[nodiscard]] auto scheduler(priority prio = priority::normal) -> pool_scheduler;

  ///
  /// The token of the context's scope, for stdexec::spawn and its relatives.
  ///
  /// Work spawned through it before shutdown() is stopped or waited for by
  /// shutdown(). Once shutdown() has begun, the scope accepts nothing more, and
  /// stdexec::spawn drops what it is given without starting it.
  ///
  /// \return The token, valid as long as the context is.
  ///
  [[nodiscard]] auto scope_token() -> stdexec::counting_scope::token;

  ///
  /// The context's pool.
  /// \return The pool, valid as long as the context is.
  ///
  [[nodiscard]] auto pool() -> thread_pool&;

  ///
  /// The context's pool.
  /// \return The pool, valid as long as the context is.
  ///
  [[nodiscard]] auto pool() const -> const thread_pool&;

  ///
  /// Whether the calling thread is one of the pool's.
  /// \return True on one of the pool's threads.
  ///
  [[nodiscard]] auto is_worker_thread() const -> bool;

  ///
  /// Closes the scope to new work, requests a stop for the work in it, and
  /// waits until all of it has completed.
  ///
  /// Work that has not started yet completes stopped without running. Work
  /// that is running is asked to stop through its stop token, and waited for
  /// either way. The pool keeps running until the context is destroyed, so
  /// its schedulers stay usable. Calling it again does nothing; a call made
  /// while another is in progress waits for that one.
  ///
  /// \param location The call site a failure reports. Left to its default.
  /// \throws arude::exception If called from one of the pool's threads, which
  ///         would wait for work that cannot finish while it waits.
  ///
  auto shutdown(std::source_location location = std::source_location::current()) -> void;

private: // Methods
  ///
  /// What shutdown() does once it has checked it may.
  ///
  auto join_scope() noexcept -> void;

private: // Variables
  thread_pool pool_;

  // After the pool, so it is destroyed first: by then it has been joined.
  stdexec::counting_scope scope_;
  std::once_flag shut_down_;
};

} // namespace arude::exec
