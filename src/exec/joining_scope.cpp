///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "arude/exec/joining_scope.hpp"

#include <stdexec/execution.hpp>

#include <atomic>
#include <mutex>
#include <tuple>

namespace arude::exec
{

///
///
joining_scope::~joining_scope() noexcept
{
  join();
}

///
///
auto joining_scope::token() noexcept -> stdexec::counting_scope::token
{
  return scope_.get_token();
}

///
///
auto joining_scope::request_stop() noexcept -> void
{
  scope_.request_stop();
}

///
///
auto joining_scope::join() noexcept -> void
{
  std::call_once(
    join_once_,
    [this]() noexcept -> void
    {
      scope_.close();
      scope_.request_stop();
      std::ignore = stdexec::sync_wait(scope_.join());
      joined_.store(true, std::memory_order_release);
    });
}

///
///
auto joining_scope::is_joined() const noexcept -> bool
{
  return joined_.load(std::memory_order_acquire);
}

} // namespace arude::exec
