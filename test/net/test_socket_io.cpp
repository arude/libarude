///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "arude/exception.hpp"
#include "arude/net/com_io.hpp"
#include "arude/net/socket_io.hpp"
#include "test/helpers/temp_directory.hpp"
#include "test/net/local_listener.hpp"

#include <asio/buffer.hpp>
#include <asio/error.hpp>
#include <asio/generic/stream_protocol.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/address_v4.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/local/connect_pair.hpp>
#include <asio/local/stream_protocol.hpp>
#include <asio/read.hpp>
#include <asio/write.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <memory>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>

namespace
{

///
/// A connected pair of TCP transports over loopback.
///
struct tcp_pair final
{
  std::unique_ptr<arude::net::com_io> client;
  std::unique_ptr<arude::net::com_io> server;
};

///
/// Connects a client to a fresh loopback listener, blocking.
/// \param context Context both ends use.
/// \return The two ends.
///
auto make_tcp_pair(asio::io_context& context) -> tcp_pair
{
  auto acceptor = asio::ip::tcp::acceptor{
    context, {asio::ip::address_v4::loopback(), 0}
  };
  const auto port = acceptor.local_endpoint().port();
  auto accepted = asio::ip::tcp::socket{context};
  acceptor.async_accept(accepted, [](std::error_code) -> void {});
  auto client = arude::net::socket_io::connect_tcp(context.get_executor(), "127.0.0.1", std::to_string(port));
  context.run();
  context.restart();
  return tcp_pair{.client = std::move(client), .server = std::make_unique<arude::net::socket_io>(std::move(accepted))};
}

} // namespace

SCENARIO("a socket_io carries bytes over TCP", "[net][socket_io]")
{
  auto context = asio::io_context{};
  auto [client, server] = make_tcp_pair(context);

  WHEN("each end describes itself")
  {
    THEN("both say tcp and name a loopback peer")
    {
      CHECK(client->description().starts_with("tcp 127.0.0.1:"));
      CHECK(server->description().starts_with("tcp 127.0.0.1:"));
      CHECK(client->is_open());
      CHECK(client->get_executor() == context.get_executor());
    }
  }

  WHEN("the client writes, blocking, and the server reads asynchronously")
  {
    asio::write(*client, asio::buffer(std::string{"hello"}));
    auto received = std::string(5, '\0');
    asio::async_read(*server, asio::buffer(received), [](std::error_code, std::size_t) -> void {});
    context.run();

    THEN("the server has the bytes")
    {
      CHECK(received == "hello");
    }
  }

  WHEN("the server writes asynchronously and the client reads, blocking")
  {
    const auto text = std::string{"world"};
    asio::async_write(*server, asio::buffer(text), [](std::error_code, std::size_t) -> void {});
    context.run();
    auto received = std::string(5, '\0');
    asio::read(*client, asio::buffer(received));

    THEN("the client has the bytes")
    {
      CHECK(received == text);
    }
  }

  WHEN("a read waits and the transport is cancelled")
  {
    auto result = std::error_code{};
    auto more = std::array<char, 1>{};
    server->async_read_some(
      asio::buffer(more), [&result](const std::error_code ec, std::size_t) -> void { result = ec; });
    server->cancel();
    context.run();

    THEN("the read is aborted and the transport stays open")
    {
      CHECK(result == asio::error::operation_aborted);
      CHECK(server->is_open());
    }
  }

  WHEN("the client closes")
  {
    client->close();
    client->close();
    auto more = std::array<char, 1>{};
    auto ec = std::error_code{};
    const auto bytes = server->read_some(asio::buffer(more), ec);

    THEN("the server reads the end of the stream")
    {
      CHECK(bytes == 0);
      CHECK(ec == asio::error::eof);
      CHECK_FALSE(client->is_open());
    }
  }
}

SCENARIO("socket_io::connect_tcp reports where it could not connect", "[net][socket_io]")
{
  auto context = asio::io_context{};

  WHEN("nothing listens on the port")
  {
    // Bound and then closed, so the port is known to be free.
    auto port = std::string{};
    {
      const auto acceptor = asio::ip::tcp::acceptor{
        context, {asio::ip::address_v4::loopback(), 0}
      };
      port = std::to_string(acceptor.local_endpoint().port());
    }

    THEN("it throws, naming the address")
    {
      try
      {
        std::ignore = arude::net::socket_io::connect_tcp(context.get_executor(), "127.0.0.1", port);
        FAIL("connect_tcp did not throw");
      }
      catch(const arude::exception<std::error_code>& e)
      {
        CHECK(e.data() == asio::error::connection_refused);
        CHECK(e.str().find("127.0.0.1:" + port) != std::string::npos);
      }
    }
  }

  WHEN("the service name does not resolve")
  {
    THEN("it throws")
    {
      CHECK_THROWS_AS(
        arude::net::socket_io::connect_tcp(context.get_executor(), "127.0.0.1", "no-such-service-name"),
        arude::exception<std::error_code>);
    }
  }
}

#if (defined ASIO_HAS_LOCAL_SOCKETS)
SCENARIO("a socket_io carries bytes over a local socket", "[net][socket_io]")
{
  auto context = asio::io_context{};

  GIVEN("a listener on a socket path")
  {
    const auto directory = test_helpers::temp_directory{"socket_io"};
    const auto path = directory.file("s.sock");
    auto acceptor = asio::local::stream_protocol::acceptor{context};
    if(const auto ec = test_helpers::listen_local(acceptor, path); ec)
    {
      SKIP("Local sockets cannot listen here: " << ec.message());
    }
    auto accepted = asio::local::stream_protocol::socket{context};
    acceptor.async_accept(accepted, [](std::error_code) -> void {});

    WHEN("a client connects and writes")
    {
      auto client = arude::net::socket_io::connect_local(context.get_executor(), path);
      context.run();
      auto server = arude::net::socket_io{std::move(accepted)};
      asio::write(*client, asio::buffer(std::string{"local"}));
      auto received = std::string(5, '\0');
      asio::read(server, asio::buffer(received));

      THEN("the server reads it, and both name the path")
      {
        CHECK(received == "local");
        CHECK(client->description() == "local " + path.string());
        CHECK(server.description() == "local " + path.string());
      }
    }
  }

  WHEN("nothing listens on the path")
  {
    const auto directory = test_helpers::temp_directory{"socket_io"};

    THEN("connect_local throws")
    {
      CHECK_THROWS_AS(
        arude::net::socket_io::connect_local(context.get_executor(), directory.file("absent.sock")),
        arude::exception<std::error_code>);
    }
  }

  WHEN("an unnamed pair is wrapped, one as a generic socket")
  {
    auto first = asio::local::stream_protocol::socket{context};
    auto second = asio::local::stream_protocol::socket{context};
    // Windows has no socketpair() for local sockets.
    auto ec = std::error_code{};
    asio::local::connect_pair(first, second, ec);
    if(ec)
    {
      SKIP("Local socket pairs are not supported here: " << ec.message());
    }
    auto a = arude::net::socket_io{std::move(first)};
    auto b = arude::net::socket_io{arude::net::socket_io::socket_t{std::move(second)}, "custom"};
    asio::write(a, asio::buffer(std::string{"x"}));
    auto received = std::array<char, 1>{};
    asio::read(b, asio::buffer(received));

    THEN("bytes flow, and the descriptions are what could be known")
    {
      CHECK(received.front() == 'x');
      CHECK(a.description() == "local (unnamed)");
      CHECK(b.description() == "custom");
      CHECK(b.socket().is_open());
    }
  }
}
#endif // #if (defined ASIO_HAS_LOCAL_SOCKETS)
