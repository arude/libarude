///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::exec::detail::pool_task, the node every operation queued on a
/// thread pool starts with, and arude::exec::detail::pool_access, the way such
/// an operation reaches the pool.
///
#pragma once

#include "arude/exec/priority.hpp"

#include <cstddef>

namespace arude::exec
{

// Only passed by reference here; the full type is in
// arude/exec/thread_pool.hpp.
class thread_pool;

} // namespace arude::exec

namespace arude::exec::detail
{

///
/// The intrusive node every operation queued on a thread pool starts with.
///
/// The pool knows nothing of the receiver behind a task, only how to run it,
/// so queueing allocates nothing: the node lives in the operation state, which
/// stays put from start() until it completes.
///
struct pool_task
{
  ///
  /// What running a task calls.
  /// \param task The task, which the callee casts back to its own type.
  /// \param stopped True where the pool is being destroyed and the task is
  ///        completed without running, false where it runs normally.
  ///
  using execute_fn_t = auto(pool_task& task, bool stopped) noexcept -> void;

  execute_fn_t* execute = nullptr; ///< Runs the task; never null once queued.
  pool_task* next = nullptr;       ///< The next task in whichever queue holds this one.
};

///
/// The one way into a thread pool's queues, kept apart from the pool's public
/// interface so that only an operation state can reach it.
///
struct pool_access final
{
  ///
  /// Queues a task on a pool.
  /// \param pool The pool to run the task on.
  /// \param task The task, which must stay where it is until it has run.
  /// \param prio The queue it goes on.
  ///
  static auto enqueue(thread_pool& pool, pool_task& task, priority prio) noexcept -> void;

  ///
  /// The number of threads a pool runs, for code that cannot include the
  /// pool's own header.
  /// \param pool The pool.
  /// \return thread_pool::thread_count().
  ///
  [[nodiscard]] static auto thread_count(const thread_pool& pool) noexcept -> std::size_t;
};

} // namespace arude::exec::detail
