///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

namespace test_helpers
{

///
/// Shuts the process-wide execution context down when a test ends, however it
/// ends.
/// The context outlives a test case, so one left running by a failed
/// assertion would make every later test that starts it fail too. Declare it
/// before anything that queues on the context, so it is destroyed after them.
///
class exec_shutdown_guard final
{
public:
  exec_shutdown_guard() = default;

  ///
  /// Shuts the context down, restartably.
  ///
  ~exec_shutdown_guard() noexcept;

  exec_shutdown_guard(const exec_shutdown_guard&) = delete;
  exec_shutdown_guard(exec_shutdown_guard&&) = delete;
  auto operator=(const exec_shutdown_guard&) -> exec_shutdown_guard& = delete;
  auto operator=(exec_shutdown_guard&&) -> exec_shutdown_guard& = delete;
};

} // namespace test_helpers
