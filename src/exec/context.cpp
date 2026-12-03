///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "arude/exec/context.hpp"
#include "arude/exception.hpp"
#include "arude/exec/joining_scope.hpp"
#include "arude/exec/pool_scheduler.hpp"
#include "arude/exec/priority.hpp"
#include "arude/exec/thread_pool.hpp"

#include <stdexec/execution.hpp>

#include <cstddef>
#include <source_location>

namespace arude::exec
{

///
///
context::context(const std::size_t thread_count, const std::source_location location)
  : pool_{thread_count, location}
{
}

///
///
context::~context() noexcept = default;

///
///
auto context::scheduler(const priority prio) -> pool_scheduler
{
  return pool_.scheduler(prio);
}

///
///
auto context::scope_token() -> stdexec::counting_scope::token
{
  return scope_.token();
}

///
///
auto context::pool() -> thread_pool&
{
  return pool_;
}

///
///
auto context::pool() const -> const thread_pool&
{
  return pool_;
}

///
///
auto context::is_worker_thread() const -> bool
{
  return pool_.is_worker_thread();
}

///
///
auto context::shutdown(const std::source_location location) -> void
{
  if(pool_.is_worker_thread())
  {
    throw exception<void>{"arude: exec::context: shutdown() called from one of the context's own threads.", location};
  }
  scope_.request_stop();
  scope_.join();
}

} // namespace arude::exec
