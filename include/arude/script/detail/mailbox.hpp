///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/detail/move_only_function.hpp"

#include <lua.h>

#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace arude::script
{

// Only held by pointer here; the full type is in arude/script/gui_dispatcher.hpp.
class gui_dispatcher;

} // namespace arude::script

namespace arude::script::detail
{

///
/// The way into a context's thread, for work arriving from any thread: a
/// signal fired elsewhere, or a sender completing on a pool.
///
/// A context on its own keeps what is posted until its owner calls
/// context::run_pending(); the owner is the thread that created it. An
/// engine attaches its core thread instead, and work is posted there.
///
/// Bound signals track the mailbox through a std::weak_ptr, so a delivery in
/// progress keeps it alive. It is closed, under its lock, before the thread
/// or the state goes: posting after that drops the work, and so can never
/// reach an engine or a state that is being destroyed.
///
class mailbox final
{
public: // Typedefs
  ///
  /// Work for the context's thread, given its state.
  ///
  using task_t = arude::detail::move_only_function_t<void(lua_State&)>;

  ///
  /// How an engine posts work to its core thread.
  ///
  using poster_t = std::function<void(task_t)>;

public: // Structors
  ///
  /// Ctor, for a context on its own: the calling thread is its owner.
  /// \param state The context's state, given to the work.
  ///
  explicit mailbox(lua_State& state);

public: // Methods
  ///
  /// Queues work for the context's thread. Safe to call from any thread.
  /// \param task The work.
  /// \return false if the mailbox is closed, and the work was dropped.
  ///
  auto post(task_t task) -> bool;

  ///
  /// Runs the work queued for a context on its own, on its owner's thread.
  /// Does nothing once an engine is attached, which runs work itself.
  /// \return How many tasks ran.
  ///
  auto run_pending() -> std::size_t;

  ///
  /// \return Whether the calling thread is the context's own: the engine's
  ///         core thread, or the owner of a context on its own. False once
  ///         closed.
  ///
  [[nodiscard]] auto is_core_thread() const -> bool;

  ///
  /// \return The engine's GUI dispatcher, or nullptr; nullptr once closed.
  ///
  [[nodiscard]] auto gui() const -> gui_dispatcher*;

  ///
  /// Hands the mailbox to an engine: work is posted to its core thread from
  /// now on, and what was queued before is posted there too.
  /// \param poster Posts work to the core thread.
  /// \param is_core_thread Says whether the calling thread is the core thread.
  /// \param gui The engine's GUI dispatcher, or nullptr.
  ///
  auto attach(poster_t poster, std::function<bool()> is_core_thread, gui_dispatcher* gui) -> void;

  ///
  /// Closes the mailbox: queued work is dropped, and later posts are refused.
  /// Waits for a post in progress to finish.
  ///
  auto close() -> void;

private: // Variables
  mutable std::mutex mutex_;
  lua_State* state_;
  std::thread::id owner_ = std::this_thread::get_id();
  std::deque<task_t> pending_;
  poster_t poster_;
  std::function<bool()> is_core_thread_;
  gui_dispatcher* gui_ = nullptr;
  bool closed_ = false;
};

///
/// A shared mailbox, as signals track it.
///
using mailbox_sptr_t = std::shared_ptr<mailbox>;

///
/// Returns the mailbox of the context that owns a state.
/// \param state A state a context opened.
/// \return Its mailbox.
///
[[nodiscard]] auto mailbox_of(lua_State& state) -> mailbox_sptr_t;

} // namespace arude::script::detail
