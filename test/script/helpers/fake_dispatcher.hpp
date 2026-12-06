///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/script/gui_dispatcher.hpp"

#include <cstddef>
#include <mutex>
#include <thread>
#include <vector>

namespace test_helpers
{

///
/// A GUI dispatcher whose GUI thread is the thread that made it, and which
/// keeps what is posted, from any thread, for the test to run.
///
class fake_dispatcher final : public arude::script::gui_dispatcher
{
public:
  ///
  /// \return How many tasks were posted and not yet run.
  ///
  [[nodiscard]] auto pending() const -> std::size_t;

  ///
  /// Runs everything posted, in order.
  ///
  auto run_pending() -> void;

private:
  ///
  /// \copydoc arude::script::gui_dispatcher::do_post
  ///
  auto do_post(arude::script::gui_task_t task) -> void override;

  ///
  /// \copydoc arude::script::gui_dispatcher::do_is_gui_thread
  ///
  [[nodiscard]] auto do_is_gui_thread() const -> bool override;

  std::thread::id gui_thread_ = std::this_thread::get_id();
  mutable std::mutex mutex_;
  std::vector<arude::script::gui_task_t> tasks_;
};

} // namespace test_helpers
