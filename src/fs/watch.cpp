///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The out-of-line reporting behind arude::fs::watch, kept here so the header
/// need not include the logging machinery.
///

#include "arude/fs/watch.hpp"
#include "arude/exception_report.hpp"
#include "arude/fs/scan_root.hpp"
#include "arude/log.hpp"

#include "arude/fs/detail/notifier.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace arude::fs::detail
{

///
///
auto report_watch_error(const std::span<const scan_root> roots, const std::exception_ptr& error) noexcept -> void
{
  try
  {
    auto bases = std::string{};
    for(const auto& root : roots)
    {
      bases += (bases.empty() ? "'" : ", '") + root.base().string() + "'";
    }
    ARUDE_LOGE("arude.fs", "Watch on {} failed: {}", bases, exception_report(error));
  }
  catch(...) // NOLINT(bugprone-empty-catch): nothing left to report through; dropped, as documented.
  {
  }
}

///
///
auto next_deadline(const monitor_state& state, const std::chrono::milliseconds interval)
  -> std::optional<std::chrono::steady_clock::time_point>
{
  if(interval <= std::chrono::milliseconds::zero())
  {
    return state.settle_at;
  }
  const auto full_at = state.last_full + interval;
  return state.settle_at ? std::min(*state.settle_at, full_at) : full_at;
}

///
///
auto hear(
  monitor_state& state,
  notification heard,
  const std::chrono::milliseconds settle,
  const std::chrono::steady_clock::time_point now) -> void
{
  for(auto& directory : heard.directories)
  {
    state.pending.try_emplace(std::move(directory), false);
  }
  state.overflow = state.overflow || heard.overflow;

  // From the first notification on, not extended by later ones, so that a
  // steady stream of them cannot put the scan off for ever.
  if(!state.settle_at && (state.overflow || !state.pending.empty()))
  {
    state.settle_at = now + settle;
  }
}

} // namespace arude::fs::detail
