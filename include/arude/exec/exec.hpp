///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The process-wide entry point to arude::exec: one arude::exec::context,
/// started and shut down explicitly, that anything may queue work on.
///
#pragma once

#include "arude/exec/pool_scheduler.hpp"
#include "arude/exec/priority.hpp"

#include <stdexec/execution.hpp>

#include <cstddef>
#include <cstdint>
#include <source_location>
#include <thread>

namespace arude::exec
{

///
/// What shutdown() leaves behind.
///
enum class shutdown_kind : std::uint8_t
{
  restartable, ///< start() may be called again afterwards.
  final        ///< Nothing may be started again in this process.
};

///
/// Starts the process-wide context: a thread pool and a scope to spawn into.
///
/// The global state is one object reached through a function-local static,
/// as with logging; it is the one place libarude keeps a context of its own.
/// A component that would rather have its collaborator injected than reach
/// for a global uses an arude::exec::context of its own, which is the same
/// thing without the static.
///
/// \code{.cpp}
/// auto main() -> int
/// {
///   arude::exec::start();
///   stdexec::spawn(stdexec::schedule(arude::exec::scheduler(arude::exec::priority::low))
///                    | stdexec::then([]() noexcept { tidy_up(); }),
///                  arude::exec::scope_token());
///   ...
///   arude::exec::shutdown(arude::exec::shutdown_kind::final);
/// }
/// \endcode
///
/// \param thread_count The number of threads. 0, which is what
///        std::thread::hardware_concurrency() returns where it cannot tell, is
///        taken as 1.
/// \param location The call site a failure reports. Left to its default.
/// \throws arude::exception If the context is already running, or after a
///         shutdown with shutdown_kind::final.
/// \throws std::system_error If a thread cannot be started.
///
auto start(
  std::size_t thread_count = std::thread::hardware_concurrency(),
  std::source_location location = std::source_location::current()) -> void;

///
/// Shuts the process-wide context down: closes its scope, stops the work in
/// it that has not run, waits for the rest, and then stops and joins the pool.
///
/// This is the only way to request the global scope's stop. It happens in two
/// steps. While the scope is being joined, scheduler() and scope_token() still
/// answer and the pool runs as before, so running work can finish what it is
/// doing: work spawned into the closed scope is dropped, and work scheduled on
/// the pool outside the scope runs normally. Then the pool is torn down, from
/// which point scheduler() and scope_token() throw, and whatever the pool
/// still holds completes stopped, as its dtor documents. Work outside the
/// scope that is still running then is waited for. Once it returns, every
/// scheduler and token handed out before is invalid. Calling it when nothing
/// is running does nothing beyond recording the kind.
///
/// If the process exits without calling it, the static's dtor does, so that
/// work still in the scope is stopped rather than the scope ending the
/// process. Calling it before main() returns is better all the same: by the
/// time static objects are destroyed, the work may need something already
/// gone.
///
/// \param kind Whether start() may be called again afterwards.
/// \param location The call site a failure reports. Left to its default.
/// \throws arude::exception If called from one of the pool's threads, which
///         would wait for work that cannot finish while it waits.
///
auto shutdown(
  shutdown_kind kind = shutdown_kind::restartable, std::source_location location = std::source_location::current())
  -> void;

///
/// A scheduler that queues on the process-wide pool.
/// \param prio The priority to queue at.
/// \param location The call site a failure reports. Left to its default.
/// \return The scheduler, valid until the next shutdown().
/// \throws arude::exception If the context is not running.
///
[[nodiscard]] auto scheduler(
  priority prio = priority::normal, std::source_location location = std::source_location::current()) -> pool_scheduler;

///
/// The token of the process-wide scope, for stdexec::spawn and its relatives.
/// \param location The call site a failure reports. Left to its default.
/// \return The token, valid until the next shutdown().
/// \throws arude::exception If the context is not running.
///
[[nodiscard]] auto scope_token(std::source_location location = std::source_location::current())
  -> stdexec::counting_scope::token;

///
/// Whether the process-wide context is running: started, and not shut down.
/// \return True while it runs, including while a shutdown is waiting.
///
[[nodiscard]] auto is_running() -> bool;

} // namespace arude::exec
