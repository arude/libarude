///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "arude/script/detail/mailbox.hpp"

#include "arude/script/context.hpp"
#include "script/detail/context_impl.hpp"

#include <lua.h>

#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

namespace arude::script::detail
{

///
///
mailbox::mailbox(lua_State& state)
  : state_{&state}
{
}

///
///
auto mailbox::post(task_t task) -> bool
{
  // The lock is held while the engine queues the work, so close() cannot
  // finish, and the engine cannot go, in between.
  const auto lock = std::scoped_lock{mutex_};
  if(closed_)
  {
    return false;
  }
  if(poster_)
  {
    poster_(std::move(task));
  }
  else
  {
    pending_.push_back(std::move(task));
  }
  return true;
}

///
///
auto mailbox::run_pending() -> std::size_t
{
  auto ran = std::size_t{0};
  while(true)
  {
    auto task = task_t{};
    {
      const auto lock = std::scoped_lock{mutex_};
      if(closed_ || poster_ || pending_.empty())
      {
        return ran;
      }
      task = std::move(pending_.front());
      pending_.pop_front();
    }
    // Outside the lock: the work may post more.
    task(*state_);
    ++ran;
  }
}

///
///
auto mailbox::is_core_thread() const -> bool
{
  const auto lock = std::scoped_lock{mutex_};
  if(closed_)
  {
    return false;
  }
  return is_core_thread_ ? is_core_thread_() : std::this_thread::get_id() == owner_;
}

///
///
auto mailbox::gui() const -> gui_dispatcher*
{
  const auto lock = std::scoped_lock{mutex_};
  return gui_;
}

///
///
auto mailbox::attach(poster_t poster, std::function<bool()> is_core_thread, gui_dispatcher* const gui) -> void
{
  const auto lock = std::scoped_lock{mutex_};
  poster_ = std::move(poster);
  is_core_thread_ = std::move(is_core_thread);
  gui_ = gui;
  while(!pending_.empty())
  {
    poster_(std::move(pending_.front()));
    pending_.pop_front();
  }
}

///
///
auto mailbox::close() -> void
{
  auto dropped = std::deque<task_t>{};
  {
    const auto lock = std::scoped_lock{mutex_};
    closed_ = true;
    // What the engine attached refers to it, and it may go once closed; a
    // sender still holding the mailbox must reach none of it.
    poster_ = nullptr;
    is_core_thread_ = nullptr;
    gui_ = nullptr;
    dropped.swap(pending_);
  }
  // Dropped outside the lock, since destroying the work may run anything.
}

///
///
auto mailbox_of(lua_State& state) -> mailbox_sptr_t
{
  return context::impl_t::owner_of(state).mailbox();
}

} // namespace arude::script::detail
