///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::script::detail::debug_hook, what a context tells a debugger
/// attached to it.
///
#pragma once

#include <lua.h>

#include <string_view>

namespace arude::script::detail
{

///
/// A debugger as a context sees it: told of the lines and instruction counts
/// it asks for, of each error a protected call is about to catch, and of each
/// line scripts print or log. Called on the context's thread; event() and
/// error() inside Lua's hook or message handler.
///
class debug_hook
{
public: // Structors / Operators
  debug_hook(const debug_hook&) = delete;
  debug_hook(debug_hook&&) = delete;
  auto operator=(const debug_hook&) -> debug_hook& = delete;
  auto operator=(debug_hook&&) -> debug_hook& = delete;

public: // Accessors
  ///
  /// Says which events, beyond the instruction counts every hook gets, the
  /// debugger wants. Read from the context's thread while the debugger may
  /// be changing it on another, so implementations keep it atomic.
  /// \return LUA_MASKLINE, or 0.
  ///
  [[nodiscard]] auto events() const -> int;

public: // Methods
  ///
  /// Tells it of a line, or of a count of instructions run. A count also
  /// reaches it on threads it runs code of its own on, so that it can stop
  /// that code if it runs too long, by raising an error.
  /// \param state The thread running.
  /// \param debug What Lua's hook was given.
  ///
  auto event(lua_State& state, lua_Debug& debug) -> void;

  ///
  /// Tells it of an error a protected call is about to catch, while the
  /// frames that raised it are still there.
  /// \param state The thread the error was raised in, with the error on top.
  ///
  auto error(lua_State& state) -> void;

  ///
  /// Tells it of a line a script printed or logged.
  /// \param channel The log channel: "lua" for print().
  /// \param message The line.
  ///
  auto output(std::string_view channel, std::string_view message) -> void;

protected: // Structors
  ///
  /// Default ctor, for the deriving class. Declared because the deleted copy
  /// ctor suppresses the implicit one.
  ///
  debug_hook() = default;

  ///
  /// Dtor. Protected and not virtual: a context shares it, through a
  /// std::shared_ptr made for the deriving class, and never deletes it
  /// through this base.
  ///
  ~debug_hook() = default;

private: // Virtuals
  ///
  /// See events().
  /// \return The events wanted.
  ///
  [[nodiscard]] virtual auto do_events() const -> int = 0;

  ///
  /// See event().
  /// \param state The thread running.
  /// \param debug What Lua's hook was given.
  ///
  virtual auto do_event(lua_State& state, lua_Debug& debug) -> void = 0;

  ///
  /// See error().
  /// \param state The thread, with the error on top.
  ///
  virtual auto do_error(lua_State& state) -> void = 0;

  ///
  /// See output().
  /// \param channel The log channel.
  /// \param message The line.
  ///
  virtual auto do_output(std::string_view channel, std::string_view message) -> void = 0;
};

///
///
inline auto debug_hook::events() const -> int
{
  return do_events();
}

///
///
inline auto debug_hook::event(lua_State& state, lua_Debug& debug) -> void
{
  do_event(state, debug);
}

///
///
inline auto debug_hook::error(lua_State& state) -> void
{
  do_error(state);
}

///
///
inline auto debug_hook::output(const std::string_view channel, const std::string_view message) -> void
{
  do_output(channel, message);
}

} // namespace arude::script::detail
