///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/net/com_io.hpp"

#include <asio/basic_stream_socket.hpp>
#include <asio/generic/stream_protocol.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/local/stream_protocol.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <source_location>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace arude::net
{

///
/// A com_io over a connected stream socket: TCP, or a local (Unix domain) socket.
///
/// Both are the same Asio class over a different protocol, and both convert
/// to asio::generic::stream_protocol, which is what this holds. The class is
/// therefore not a template, and a TCP link and a local one are the same type
/// to everything above.
///
/// TCP sockets get TCP_NODELAY: com_prot writes small control frames and
/// waits for small acknowledgements, which is the pattern Nagle's algorithm and
/// delayed acknowledgements together stall by tens of milliseconds.
///
class socket_io final : public com_io
{
public: // Typedefs
  ///
  /// The socket type held, which every stream socket converts to.
  ///
  using socket_t = asio::generic::stream_protocol::socket;

public: // Structors
  ///
  /// Takes over a connected TCP socket.
  /// \param socket Connected socket, moved from.
  ///
  explicit socket_io(asio::ip::tcp::socket&& socket);

#if (defined ASIO_HAS_LOCAL_SOCKETS)
  ///
  /// Takes over a connected local socket.
  /// \param socket Connected socket, moved from.
  ///
  explicit socket_io(asio::local::stream_protocol::socket&& socket);
#endif // #if (defined ASIO_HAS_LOCAL_SOCKETS)

  ///
  /// Takes over a connected socket of any other stream protocol.
  /// \param socket Connected socket, moved from.
  /// \param description What description() returns, since a generic socket cannot say.
  ///
  socket_io(socket_t&& socket, std::string description);

  ///
  /// Closes the socket.
  ///
  ~socket_io() noexcept override;

  socket_io(const socket_io&) = delete;
  socket_io(socket_io&&) = delete;

public: // Operators
  auto operator=(const socket_io&) -> socket_io& = delete;
  auto operator=(socket_io&&) -> socket_io& = delete;

public: // Methods
  ///
  /// Connects to a TCP service, blocking.
  /// \param executor Executor the transport's asynchronous operations use.
  /// \param host Host name or address.
  /// \param service Port number or service name.
  /// \param loc Call site, reported by the exception; leave defaulted.
  /// \return The connected transport.
  /// \throws arude::exception<std::error_code> If the name does not resolve or no address accepts.
  ///
  [[nodiscard]] static auto connect_tcp(
    const executor_type& executor,
    std::string_view host,
    std::string_view service,
    std::source_location loc = std::source_location::current()) -> std::unique_ptr<socket_io>;

#if (defined ASIO_HAS_LOCAL_SOCKETS)
  ///
  /// Connects to a local socket, blocking.
  /// \param executor Executor the transport's asynchronous operations use.
  /// \param path Filesystem path of the socket.
  /// \param loc Call site, reported by the exception; leave defaulted.
  /// \return The connected transport.
  /// \throws arude::exception<std::error_code> If nothing is listening there.
  ///
  [[nodiscard]] static auto connect_local(
    const executor_type& executor,
    const std::filesystem::path& path,
    std::source_location loc = std::source_location::current()) -> std::unique_ptr<socket_io>;
#endif // #if (defined ASIO_HAS_LOCAL_SOCKETS)

  ///
  /// Returns the socket, for options this class does not set.
  /// \return The socket.
  ///
  [[nodiscard]] auto socket() -> socket_t&;

private: // Overrides
  [[nodiscard]] auto do_get_executor() const -> executor_type override;
  [[nodiscard]] auto do_is_open() const -> bool override;
  [[nodiscard]] auto do_description() const -> std::string override;
  auto do_read_some(const mutable_buffers_t& buffers, std::error_code& ec) -> std::size_t override;
  auto do_write_some(const const_buffers_t& buffers, std::error_code& ec) -> std::size_t override;
  auto do_async_read_some(const mutable_buffers_t& buffers, completion_handler_t handler) -> void override;
  auto do_async_write_some(const const_buffers_t& buffers, completion_handler_t handler) -> void override;
  auto do_cancel() -> void override;
  auto do_close() -> void override;

private: // Variables
  // Ahead of the socket, so that a ctor can describe a socket before moving it in.
  std::string description_;
  socket_t socket_;
};

} // namespace arude::net
