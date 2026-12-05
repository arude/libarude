///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <string_view>
#include <thread>

namespace arude::net::detail
{

///
/// Lets an engine that outlives its owner call back into the owner safely.
///
/// The owner's dtor closes the gate. From then on no callback runs, and close()
/// itself waits for one already running, so when the dtor returns nothing of
/// the owner is in use. A callback that destroys the owner closes the gate from
/// inside itself; that is detected, and close() does not wait for itself.
///
class callback_gate final
{
public: // Methods
  ///
  /// Runs a callback, unless the gate is closed.
  /// An exception it throws is logged and goes no further.
  ///
  /// \param callback What to run.
  /// \param what Who is calling back, for the log.
  ///
  auto run(const std::function<void()>& callback, std::string_view what) -> void;

  ///
  /// Closes the gate, waiting for a running callback unless it is this thread's.
  ///
  auto close() noexcept -> void;

private: // Variables
  std::mutex mutex_;
  std::atomic<std::thread::id> running_thread_;
  bool closed_ = false;
};

} // namespace arude::net::detail
