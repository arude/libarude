///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "test/script/helpers/fake_dispatcher.hpp"

#include "arude/script/gui_dispatcher.hpp"

#include <cstddef>
#include <thread>
#include <utility>

namespace test_helpers
{

///
///
auto fake_dispatcher::pending() const -> std::size_t
{
  return tasks_.size();
}

///
///
auto fake_dispatcher::run_pending() -> void
{
  for(auto& task : std::exchange(tasks_, {}))
  {
    task();
  }
}

///
///
auto fake_dispatcher::do_post(arude::script::gui_task_t task) -> void
{
  tasks_.push_back(std::move(task));
}

///
///
auto fake_dispatcher::do_is_gui_thread() const -> bool
{
  return std::this_thread::get_id() == gui_thread_;
}

} // namespace test_helpers
