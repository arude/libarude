///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/exec/detail/pool_task.hpp"
#include "arude/exec/pool_scheduler.hpp"
#include "arude/exec/priority.hpp"
#include "arude/pimpl_owner.hpp"

#include <cstddef>
#include <source_location>

namespace arude::exec
{

///
/// A fixed set of threads that runs work queued through its schedulers, at two
/// priorities.
///
/// Every worker has a queue of its own for normal work. Normal work queued from
/// a worker goes on that worker's queue; queued from any other thread, it is
/// spread over the workers' queues in turn. A worker whose own queue is empty
/// steals from the others before it sleeps.
///
/// Low work goes on a single queue shared by every worker. A worker takes from
/// it when it finds no normal work anywhere, and in any case on every
/// low_priority_interval-th task it takes, so that low work makes progress
/// however much normal work keeps arriving.
///
/// Nothing is allocated to queue work: the queues are intrusive, threaded
/// through the operation states themselves.
///
/// \code{.cpp}
/// auto pool = arude::exec::thread_pool{4};
/// auto work = stdexec::schedule(pool.scheduler(arude::exec::priority::low))
///           | stdexec::then([] { return 42; });
/// auto [value] = stdexec::sync_wait(std::move(work)).value();
/// \endcode
///
/// \note The pool can be neither copied nor moved: every scheduler it handed
/// out points at it.
///
class thread_pool final : private pimpl_owner<thread_pool>
{
  friend struct detail::pool_access;

public:         // Typedefs
  class impl_t; // Defined in thread_pool.cpp.

public: // Constants
  ///
  /// How often a worker takes low work ahead of normal work: on every task it
  /// takes whose running count is a multiple of this.
  ///
  static constexpr auto low_priority_interval = std::size_t{16};

public: // Structors
  ///
  /// Ctor, which starts the threads.
  ///
  /// Starting the threads is what makes a pool a pool, so it is done here
  /// rather than in a separate init step, as std::thread's own ctor does. If
  /// one cannot be started, those already running are stopped and joined
  /// before the exception leaves.
  ///
  /// \param thread_count The number of threads, at least 1.
  /// \param location The call site a failure reports. Left to its default.
  /// \throws arude::exception If thread_count is 0.
  /// \throws std::system_error If a thread cannot be started.
  ///
  explicit thread_pool(std::size_t thread_count, std::source_location location = std::source_location::current());

  ///
  /// Dtor, which stops the threads after the task each is running, joins
  /// them, and completes everything still queued with set_stopped().
  ///
  /// Work the pool's own threads queue while they finish is completed the
  /// same way, here, after they are joined; anything queued once a queue has
  /// been drained completes stopped at once, on the thread that queued it.
  /// Other threads must not queue on the pool once this has begun, as with
  /// any object being destroyed. Must not be called from one of the pool's
  /// own threads.
  ///
  ~thread_pool() noexcept;

  ///
  /// Schedulers point at the pool, so it is not copied.
  ///
  thread_pool(const thread_pool&) = delete;

  ///
  /// Schedulers point at the pool, so it is not moved either.
  ///
  thread_pool(thread_pool&&) = delete;

public: // Operators
  ///
  /// \see thread_pool(const thread_pool&)
  ///
  auto operator=(const thread_pool&) -> thread_pool& = delete;

  ///
  /// \see thread_pool(thread_pool&&)
  ///
  auto operator=(thread_pool&&) -> thread_pool& = delete;

public: // Methods
  ///
  /// A scheduler that queues on this pool.
  /// \param prio The priority to queue at.
  /// \return The scheduler, valid as long as the pool is.
  ///
  [[nodiscard]] auto scheduler(priority prio = priority::normal) -> pool_scheduler;

  ///
  /// The number of threads the pool runs.
  /// \return The count, as given to the ctor.
  ///
  [[nodiscard]] auto thread_count() const -> std::size_t;

  ///
  /// The pool the calling thread works for.
  /// \return The pool, or nullptr on a thread that is not a pool's worker.
  ///         Valid to compare until the pool's dtor has returned, and to use
  ///         only while the pool is alive.
  ///
  [[nodiscard]] static auto current() -> const thread_pool*;

  ///
  /// Whether the calling thread is one of this pool's.
  /// \return True on one of the pool's threads.
  ///
  [[nodiscard]] auto is_worker_thread() const -> bool;

private: // Methods
  ///
  /// Queues a task; what detail::pool_access forwards to.
  /// \param task The task, which must stay where it is until it has run.
  /// \param prio The queue it goes on.
  ///
  auto enqueue(detail::pool_task& task, priority prio) noexcept -> void;
};

} // namespace arude::exec
