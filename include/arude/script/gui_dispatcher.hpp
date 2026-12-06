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

#include <utility>

namespace arude::script
{

///
/// A piece of work for the GUI thread.
///
using gui_task_t = arude::detail::move_only_function_t<void()>;

///
/// How the scripting engine reaches the host's GUI thread.
///
/// libarude knows nothing of any GUI toolkit; the host implements this, as
/// libarudeqt does with QMetaObject::invokeMethod and Qt::QueuedConnection,
/// and hands it to the engine. Only C++ work ever crosses to the GUI thread:
/// a Lua function belongs to its state and runs on the core thread alone.
///
/// The engine uses it to keep one rule: the GUI thread never waits for the
/// core thread, so the interface never stalls. A deriving class implements
/// do_post() and do_is_gui_thread().
///
class gui_dispatcher
{
public: // Structors / Operators
  ///
  /// Dtor. Public and virtual: the engine shares ownership of a dispatcher
  /// through this base.
  ///
  virtual ~gui_dispatcher() = default;

  ///
  /// A dispatcher stands for one thread, so it is not copied.
  ///
  gui_dispatcher(const gui_dispatcher&) = delete;

  ///
  /// Nor moved: the engine holds it by pointer.
  ///
  gui_dispatcher(gui_dispatcher&&) = delete;

  ///
  /// \see gui_dispatcher(const gui_dispatcher&)
  ///
  auto operator=(const gui_dispatcher&) -> gui_dispatcher& = delete;

  ///
  /// \see gui_dispatcher(gui_dispatcher&&)
  ///
  auto operator=(gui_dispatcher&&) -> gui_dispatcher& = delete;

public: // Methods
  ///
  /// Queues work to run on the GUI thread, in the order it was posted, and
  /// returns without waiting for it. Safe to call from any thread.
  /// \param task The work.
  ///
  auto post(gui_task_t task) -> void;

  ///
  /// Says whether the calling thread is the GUI thread.
  /// \return Whether it is.
  ///
  [[nodiscard]] auto is_gui_thread() const -> bool;

protected: // Structors
  ///
  /// Default ctor, for the deriving class. Declared because the deleted copy
  /// ctor suppresses the implicit one.
  ///
  gui_dispatcher() = default;

private: // Virtuals
  ///
  /// Queues work on the GUI thread; see post().
  /// \param task The work.
  ///
  virtual auto do_post(gui_task_t task) -> void = 0;

  ///
  /// Says whether the calling thread is the GUI thread; see is_gui_thread().
  /// \return Whether it is.
  ///
  [[nodiscard]] virtual auto do_is_gui_thread() const -> bool = 0;
};

///
///
inline auto gui_dispatcher::post(gui_task_t task) -> void
{
  do_post(std::move(task));
}

///
///
inline auto gui_dispatcher::is_gui_thread() const -> bool
{
  return do_is_gui_thread();
}

} // namespace arude::script
