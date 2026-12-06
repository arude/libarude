///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "arude/net/detail/callback_gate.hpp"

#include "arude/exception_report.hpp"
#include "arude/log.hpp"

#include <functional>
#include <mutex>
#include <string_view>
#include <thread>

namespace arude::net::detail
{

///
///
auto callback_gate::run(const std::function<void()>& callback, const std::string_view what) -> void
{
  const auto lock = std::scoped_lock{mutex_};
  if(closed_)
  {
    return;
  }
  running_thread_ = std::this_thread::get_id();
  try
  {
    callback();
  }
  catch(...)
  {
    ARUDE_LOGE("arude.net", "{}: a handler failed: {}", what, exception_report());
  }
  running_thread_ = std::thread::id{};
}

///
///
auto callback_gate::close() noexcept -> void
{
  try
  {
    // Called from a callback, the lock is already held by this thread, and
    // waiting for it would never end.
    if(running_thread_.load() == std::this_thread::get_id())
    {
      closed_ = true;
      return;
    }
    const auto lock = std::scoped_lock{mutex_};
    closed_ = true;
  }
  catch(...) // NOLINT(bugprone-empty-catch): only a failing mutex can throw here, and there is nowhere to report it.
  {
  }
}

} // namespace arude::net::detail
