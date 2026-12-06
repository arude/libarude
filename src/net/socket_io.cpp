///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "arude/net/socket_io.hpp"

#include "arude/exception.hpp"
#include "arude/net/com_io.hpp"

#include <asio/connect.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/local/stream_protocol.hpp>
#include <asio/socket_base.hpp>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <format>
#include <memory>
#include <source_location>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace arude::net
{

namespace
{

///
/// Describes a TCP socket by its peer, or says it has none.
/// \param socket The socket.
/// \return "tcp address:port".
///
auto describe(const asio::ip::tcp::socket& socket) -> std::string
{
  auto ec = std::error_code{};
  const auto peer = socket.remote_endpoint(ec);
  if(ec)
  {
    return "tcp (not connected)";
  }
  return std::format("tcp {}:{}", peer.address().to_string(), peer.port());
}

///
/// Turns off Nagle's algorithm on a TCP socket and hands it on.
/// Failure is not fatal: the socket still works, only less promptly.
///
/// \param socket The socket, moved from.
/// \return The same socket.
///
auto with_no_delay(asio::ip::tcp::socket&& socket) -> asio::ip::tcp::socket
{
  auto ec = std::error_code{};
  socket.set_option(asio::ip::tcp::no_delay{true}, ec);
  return std::move(socket);
}

#if (defined ASIO_HAS_LOCAL_SOCKETS)
///
/// Returns a local endpoint's path, up to its first NUL.
/// macOS gives an unnamed socket's address as a run of NULs rather than an
/// empty path, and Asio keeps them. A Linux abstract name starts with a NUL,
/// so it comes out empty too, and its socket is described as unnamed.
///
/// \param endpoint The endpoint.
/// \return The path, empty for an unnamed socket.
///
auto path_of(const asio::local::stream_protocol::endpoint& endpoint) -> std::string
{
  auto path = endpoint.path();
  path.erase(std::ranges::find(path, '\0'), path.end());
  return path;
}

///
/// Describes a local socket by its path.
/// The connecting side's own end is usually unnamed, so the peer's name is
/// tried first and the local one second.
///
/// \param socket The socket.
/// \return "local path".
///
auto describe(const asio::local::stream_protocol::socket& socket) -> std::string
{
  auto ec = std::error_code{};
  auto path = path_of(socket.remote_endpoint(ec));
  if(ec || path.empty())
  {
    path = path_of(socket.local_endpoint(ec));
  }
  return path.empty() ? std::string{"local (unnamed)"} : std::format("local {}", path);
}
#endif // #if (defined ASIO_HAS_LOCAL_SOCKETS)

} // namespace

///
///
socket_io::socket_io(asio::ip::tcp::socket&& socket)
  : description_{describe(socket)}
  , socket_{with_no_delay(std::move(socket))}
{
}

#if (defined ASIO_HAS_LOCAL_SOCKETS)
///
///
socket_io::socket_io(asio::local::stream_protocol::socket&& socket)
  : description_{describe(socket)}
  , socket_{std::move(socket)}
{
}
#endif // #if (defined ASIO_HAS_LOCAL_SOCKETS)

///
///
socket_io::socket_io(socket_t&& socket, std::string description)
  : description_{std::move(description)}
  , socket_{std::move(socket)}
{
}

///
///
socket_io::~socket_io() noexcept
{
  auto ec = std::error_code{};
  socket_.close(ec);
}

///
///
auto socket_io::connect_tcp(
  const executor_type& executor,
  const std::string_view host,
  const std::string_view service,
  const std::source_location loc) -> std::unique_ptr<socket_io>
{
  auto resolver = asio::ip::tcp::resolver{executor};
  auto ec = std::error_code{};
  const auto endpoints = resolver.resolve(host, service, ec);
  if(ec)
  {
    throw exception<std::error_code>{
      std::format("socket_io: resolving {}:{} failed: {}", host, service, ec.message()), ec, loc};
  }
  auto socket = asio::ip::tcp::socket{executor};
  std::ignore = asio::connect(socket, endpoints, ec);
  if(ec)
  {
    throw exception<std::error_code>{
      std::format("socket_io: connecting to {}:{} failed: {}", host, service, ec.message()), ec, loc};
  }
  return std::make_unique<socket_io>(std::move(socket));
}

#if (defined ASIO_HAS_LOCAL_SOCKETS)
///
///
auto socket_io::connect_local(
  const executor_type& executor, const std::filesystem::path& path, const std::source_location loc)
  -> std::unique_ptr<socket_io>
{
  auto socket = asio::local::stream_protocol::socket{executor};
  auto ec = std::error_code{};
  socket.connect(asio::local::stream_protocol::endpoint{path.string()}, ec);
  if(ec)
  {
    throw exception<std::error_code>{
      std::format("socket_io: connecting to {} failed: {}", path.string(), ec.message()), ec, loc};
  }
  return std::make_unique<socket_io>(std::move(socket));
}
#endif // #if (defined ASIO_HAS_LOCAL_SOCKETS)

///
///
auto socket_io::socket() -> socket_t&
{
  return socket_;
}

///
///
auto socket_io::do_get_executor() const -> executor_type
{
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): Asio's get_executor() is not const, and copies a handle.
  return const_cast<socket_t&>(socket_).get_executor();
}

///
///
auto socket_io::do_is_open() const -> bool
{
  return socket_.is_open();
}

///
///
auto socket_io::do_description() const -> std::string
{
  return description_;
}

///
///
auto socket_io::do_read_some(const mutable_buffers_t& buffers, std::error_code& ec) -> std::size_t
{
  return socket_.read_some(buffers, ec);
}

///
///
auto socket_io::do_write_some(const const_buffers_t& buffers, std::error_code& ec) -> std::size_t
{
  return socket_.write_some(buffers, ec);
}

///
///
auto socket_io::do_async_read_some(const mutable_buffers_t& buffers, completion_handler_t handler) -> void
{
  socket_.async_read_some(buffers, std::move(handler));
}

///
///
auto socket_io::do_async_write_some(const const_buffers_t& buffers, completion_handler_t handler) -> void
{
  socket_.async_write_some(buffers, std::move(handler));
}

///
///
auto socket_io::do_cancel() -> void
{
  auto ec = std::error_code{};
  socket_.cancel(ec);
}

///
///
auto socket_io::do_close() -> void
{
  // Shut down first, so the peer sees the end of the stream even if another
  // handle to the same socket keeps it open.
  auto ec = std::error_code{};
  socket_.shutdown(asio::socket_base::shutdown_both, ec);
  socket_.close(ec);
}

} // namespace arude::net
