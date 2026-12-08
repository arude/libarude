///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/pimpl_owner.hpp"

#include <cstdint>
#include <memory>
#include <source_location>

namespace arude::script
{

// Only taken by reference here; the full type is in arude/script/engine.hpp.
class engine;

} // namespace arude::script

namespace arude::script
{

///
/// Carries a debug_session over TCP, so that VS Code can attach to an engine:
///
/// ```json
/// { "name": "Attach", "type": "node", "request": "attach", "debugServer": 4711 }
/// ```
///
/// It listens on the loopback interface alone, so only a client on the same
/// machine can attach, and serves one client at a time: a client that
/// connects while another is attached takes its place. Messages are framed
/// as the Debug Adapter Protocol frames them, each with a Content-Length
/// header. The server runs a thread of its own for the network.
///
/// Absent from a build with ARUDE_NO_NET, which has no Asio to build it on.
///
// NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): the copy members come deleted from arude::noncopyable.
class dap_server final : private pimpl_owner<dap_server>
{
public: // Typedefs
  ///
  /// The implementation, defined in src/script; incomplete everywhere else.
  ///
  class impl_t;

public: // Constants
  ///
  /// The port the examples and the plan use.
  ///
  static constexpr auto default_port = std::uint16_t{4711};

public: // Structors / Operators
  ///
  /// Stops listening, ends the client's session as debug_session's
  /// destructor does, and joins the network thread.
  ///
  ~dap_server();

  ///
  /// Takes over other's server; other may then only be destroyed or
  /// assigned to.
  /// \param other The server to move from.
  ///
  dap_server(dap_server&& other) noexcept;

  ///
  /// Stops this server and takes over other's.
  /// \param other The server to move from.
  /// \return This server.
  ///
  auto operator=(dap_server&& other) noexcept -> dap_server&;

public: // Factories
  ///
  /// Listens for a debugger client on the loopback interface.
  /// \param lua The engine clients debug, which must outlive the server and
  ///        stay where it is.
  /// \param port The port; 0 for any free one, which port() then names.
  /// \param loc The caller, reported by an exception.
  /// \return The server, listening.
  /// \throws exception_t With script_error::network if it cannot listen on
  ///         the port, such as one that is taken.
  /// \throws std::system_error If the thread cannot be started.
  ///
  [[nodiscard]] static auto
  listen(engine& lua, std::uint16_t port = default_port, std::source_location loc = std::source_location::current())
    -> dap_server;

public: // Accessors
  ///
  /// \return The port it listens on.
  ///
  [[nodiscard]] auto port() const -> std::uint16_t;

private: // Structors / Operators
  ///
  /// Ctor. Takes the implementation, already listening.
  /// \param impl The implementation.
  ///
  explicit dap_server(std::unique_ptr<impl_t> impl);
};

} // namespace arude::script
