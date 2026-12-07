///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::net::com_host, with its configuration and signals.
///
#pragma once

#include "arude/net/com_io.hpp"
#include "arude/net/com_prot.hpp"
#include "arude/net/com_prot_types.hpp"
#include "arude/signal_owner.hpp"
#include "arude/sigslot/sig.hpp"

#include <asio/any_io_executor.hpp>

#include <cstddef>
#include <memory>
#include <source_location>
#include <vector>

namespace arude::net::detail
{

// The engine, defined in src/net/com_host.cpp, shared with the asynchronous
// operations it starts.
class com_host_core;

} // namespace arude::net::detail

namespace arude::net
{

///
/// How a com_host behaves.
///
struct com_host_config final
{
  ///
  /// Configuration of every session it hosts. The grace period is how long a
  /// session whose client vanished is kept for it to come back.
  ///
  com_prot_config session{};

  ///
  /// Most sessions at once; zero for no limit. A new client beyond it takes
  /// the place of a suspended session, the one opened first if there are
  /// several, and is turned away with CLOSE going_away if there is none. A
  /// client resuming its own session is never turned away.
  ///
  std::size_t max_sessions = 0;
};

///
/// The signals a com_host emits, from its handler executor, one at a time.
///
struct com_host_signals final
{
  ///
  /// A client opened a new session. Emitted before the session's first
  /// message can arrive, so this is where its handlers go.
  ///
  sigslot::sig<void(const std::shared_ptr<com_prot>&)> on_session_opened;

  ///
  /// A session ended, and the host let go of it.
  ///
  sigslot::sig<void(const std::shared_ptr<com_prot>&, const close_info&)> on_session_closed;
};

///
/// The host side of com_prot for any number of clients.
///
/// Hand it every transport a listener accepts, over TCP, a local socket or
/// anything else. It reads the HELLO, and either gives the transport to the
/// session whose token the client offers, or opens a new session for it. A
/// client therefore resumes its session over a new connection even while the
/// host still thinks the old one is alive, which is what frees a host whose
/// client vanished without a trace.
///
/// \code{.cpp}
/// auto host = arude::net::com_host{context.get_executor()};
/// std::ignore = host.sigs().on_session_opened.connect(
///   [](const std::shared_ptr<arude::net::com_prot>& session) -> void
///   { session->on_message(msg::request, [session](arude::net::received_message m) -> void { reply(*session, m); });
///   });
/// // For every accepted socket:
/// host.accept(std::make_unique<arude::net::socket_io>(std::move(socket)));
/// \endcode
///
/// Every method may be called from any thread.
///
class com_host final : public signal_owner<com_host_signals>
{
public: // Typedefs
  ///
  /// Executor everything runs on.
  ///
  using executor_t = asio::any_io_executor;

public: // Structors
  ///
  /// Makes a host with no sessions, whose sessions' handlers run on the I/O executor.
  /// \param io_executor Executor the protocol runs on.
  /// \param config Configuration.
  ///
  explicit com_host(const executor_t& io_executor, const com_host_config& config = {});

  ///
  /// Makes a host with no sessions, whose sessions' handlers and its own signals
  /// run on an executor of their own.
  /// \param io_executor Executor the protocol runs on.
  /// \param handler_executor Executor handlers and signals run on.
  /// \param config Configuration.
  ///
  com_host(const executor_t& io_executor, const executor_t& handler_executor, const com_host_config& config = {});

  ///
  /// Closes every session, telling the clients the process is going away.
  /// No signal of this host runs after this returns; a session someone else
  /// still holds keeps its own handlers until it is destroyed.
  ///
  ~com_host() noexcept;

  com_host(const com_host&) = delete;
  com_host(com_host&&) = delete;

public: // Operators
  auto operator=(const com_host&) -> com_host& = delete;
  auto operator=(com_host&&) -> com_host& = delete;

public: // Methods
  ///
  /// Takes an accepted transport and finds or opens its session.
  /// A transport that sends no valid HELLO within the session handshake
  /// timeout is closed.
  ///
  /// \param io Accepted transport.
  /// \param loc Call site, reported by the exception; leave defaulted.
  /// \throws arude::exception If io is null.
  ///
  auto accept(std::unique_ptr<com_io> io, std::source_location loc = std::source_location::current()) -> void;

  ///
  /// Returns the sessions currently held: established, suspended or handshaking.
  /// \return The sessions.
  ///
  [[nodiscard]] auto sessions() const -> std::vector<std::shared_ptr<com_prot>>;

  ///
  /// Closes every session.
  /// \param reason Reason given to the clients.
  ///
  auto close_all(close_reason reason = close_reason::going_away) -> void;

private: // Variables
  std::shared_ptr<detail::com_host_core> core_;
};

} // namespace arude::net
