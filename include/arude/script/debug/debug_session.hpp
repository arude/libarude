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
#include "arude/pimpl_owner.hpp"

#include <string>
#include <string_view>

namespace arude::script
{

// Only taken by reference here; the full type is in arude/script/engine.hpp.
class engine;

} // namespace arude::script

namespace arude::script
{

///
/// A debugger client's session with an engine, in the Debug Adapter
/// Protocol that VS Code speaks: breakpoints, with conditions, hit counts
/// and logpoints; stepping; the call stack, with each frame's locals,
/// upvalues and globals, and the base library and modules every script
/// shares; bound objects shown through their getters;
/// expressions evaluated in a frame, and variables assigned, a bound
/// object's through its setter; and stopping where an error is raised that
/// the script does not catch itself.
///
/// The session knows nothing of how messages travel. receive() takes each
/// request as JSON text, and the send function gets each response and event,
/// so a test drives it directly, and dap_server carries it over TCP.
///
/// A breakpoint holds the engine's core thread inside Lua, so nothing else
/// runs on it until the client says to go on; the GUI thread, which never
/// waits for the core thread, carries on. While a thread is held its call
/// does not time out. What the debugger runs for the client, such as an
/// expression or a getter, has a second of its own.
///
/// Breakpoints are matched by file on disk, so they work for scripts loaded
/// from a folder backend, or any backend whose vfs_backend::native_path()
/// answers. One session is attached at a time: a newer one replaces it.
///
// NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): the copy members come deleted from arude::noncopyable.
class debug_session final : private pimpl_owner<debug_session>
{
public: // Typedefs
  ///
  /// The implementation, defined in src/script; incomplete everywhere else.
  ///
  class impl_t;

  ///
  /// Sends one message to the client: the JSON text, without the framing a
  /// transport adds. Called from the thread calling receive() and from the
  /// core thread, one call at a time, and never once the session is
  /// destroyed.
  ///
  using send_t = arude::detail::move_only_function_t<void(std::string message)>;

public: // Structors / Operators
  ///
  /// Attaches to an engine, on its core thread, as soon as it gets there.
  /// \param lua The engine, which must outlive the session and stay where
  ///        it is.
  /// \param send Where messages go.
  ///
  debug_session(engine& lua, send_t send);

  ///
  /// Ends the session: nothing more is sent, a thread held at a breakpoint
  /// goes on, and the debugger is detached on the core thread.
  ///
  ~debug_session();

  ///
  /// Takes over other's session; other may then only be destroyed or
  /// assigned to.
  /// \param other The session to move from.
  ///
  debug_session(debug_session&& other) noexcept;

  ///
  /// Ends this session and takes over other's.
  /// \param other The session to move from.
  /// \return This session.
  ///
  auto operator=(debug_session&& other) noexcept -> debug_session&;

public: // Methods
  ///
  /// Takes one request from the client. Requests that need Lua, such as
  /// stackTrace or evaluate, are answered from the core thread while it is
  /// held, and refused while it runs; the rest are answered at once. Call it
  /// from one thread at a time, never the core thread.
  /// \param message The request's JSON text. Anything that is not a request
  ///        is ignored.
  ///
  auto receive(std::string_view message) -> void;
};

} // namespace arude::script
