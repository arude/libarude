///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// A com_host serving several clients: opening sessions, routing a resuming
/// client to its session even over a link the host still thinks alive, the
/// session limit, and transports that never say HELLO.
///

#include "arude/exception.hpp"
#include "arude/net/com_host.hpp"
#include "arude/net/com_io.hpp"
#include "arude/net/com_prot.hpp"
#include "arude/net/com_prot_types.hpp"
#include "arude/net/detail/com_frame.hpp"
#include "arude/net/memory_io.hpp"
#include "arude/net/socket_io.hpp"
#include "test/helpers/temp_directory.hpp"
#include "test/net/com_prot_harness.hpp"
#include "test/net/local_listener.hpp"

#include <asio/buffer.hpp>
#include <asio/io_context.hpp>
#include <asio/local/stream_protocol.hpp>
#include <asio/write.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

// NOLINTBEGIN(bugprone-unchecked-optional-access): each optional is REQUIREd first, which tidy cannot see.

namespace
{

using namespace std::chrono_literals;
using arude::net::com_state;
using com_prot_test::numbered;
using com_prot_test::recorder;
using com_prot_test::run_until;

///
/// Message ids the tests use.
///
// NOLINTNEXTLINE(performance-enum-size): message_id_t is what lets the enum name message ids.
enum class msg : arude::net::message_id_t
{
  echo = 2
};

///
/// A com_host whose every session echoes what it gets, and counts of its signals.
///
class echo_host final
{
public: // Structors
  ///
  /// Makes the host.
  ///
  echo_host(asio::io_context& context, const arude::net::com_host_config& config);

public: // Methods
  ///
  /// Links a client to the host over a fresh memory pair, the client's end cuttable.
  /// \return The client's end, to cut it later.
  ///
  auto link(arude::net::com_prot& client) -> com_prot_test::cuttable_io*;

  ///
  /// Returns the host under test.
  ///
  [[nodiscard]] auto host() -> arude::net::com_host&;

  ///
  /// Returns how many sessions were opened.
  ///
  [[nodiscard]] auto opened() const -> int;

  ///
  /// Returns how many sessions were closed.
  ///
  [[nodiscard]] auto closed() const -> int;

private: // Variables
  asio::io_context* context_;
  arude::net::com_host host_;
  int opened_ = 0;
  int closed_ = 0;
};

///
///
echo_host::echo_host(asio::io_context& context, const arude::net::com_host_config& config)
  : context_{&context}
  , host_{context.get_executor(), config}
{
  std::ignore = host_.sigs().on_session_opened.connect(
    [this](const std::shared_ptr<arude::net::com_prot>& session) -> void
    {
      ++opened_;
      session->on_message(
        msg::echo,
        [weak = std::weak_ptr<arude::net::com_prot>{session}](arude::net::received_message message) -> void
        {
          if(const auto s = weak.lock())
          {
            s->send(msg::echo, std::move(message.body));
          }
        });
    });
  std::ignore = host_.sigs().on_session_closed.connect(
    [this](const std::shared_ptr<arude::net::com_prot>&, const arude::net::close_info&) -> void { ++closed_; });
}

///
///
auto echo_host::link(arude::net::com_prot& client) -> com_prot_test::cuttable_io*
{
  auto [a, b] = arude::net::memory_io::make_pair(context_->get_executor());
  auto cuttable = std::make_unique<com_prot_test::cuttable_io>(std::move(a));
  auto* const raw = cuttable.get();
  host_.accept(std::move(b));
  client.connect(std::move(cuttable));
  return raw;
}

///
///
auto echo_host::host() -> arude::net::com_host&
{
  return host_;
}

///
///
auto echo_host::opened() const -> int
{
  return opened_;
}

///
///
auto echo_host::closed() const -> int
{
  return closed_;
}

namespace d = arude::net::detail;

///
/// Reads everything a transport delivers until its stream ends, running the context meanwhile.
///
auto read_to_end(asio::io_context& context, arude::net::com_io& io) -> std::vector<std::byte>
{
  auto received = std::vector<std::byte>{};
  auto done = false;
  auto chunk = std::array<std::byte, 256>{};
  auto read_next = std::function<void()>{};
  read_next = [&] -> void
  {
    io.async_read_some(
      asio::buffer(chunk),
      [&](const std::error_code ec, const std::size_t bytes) -> void
      {
        received.insert(received.end(), chunk.begin(), std::next(chunk.begin(), static_cast<std::ptrdiff_t>(bytes)));
        if(ec)
        {
          done = true;
          return;
        }
        read_next();
      });
  };
  read_next();
  REQUIRE(run_until(context, [&done] -> bool { return done; }));
  return received;
}

///
/// A configuration without keepalives, so a cut link stays unnoticed.
///
auto quiet() -> arude::net::com_prot_config
{
  auto config = arude::net::com_prot_config{};
  config.keepalive = 0ms;
  return config;
}

} // namespace

SCENARIO("a com_host opens a session for each client", "[net][com_host]")
{
  auto context = asio::io_context{};
  auto host = echo_host{context, {}};
  auto first = arude::net::com_prot{context.get_executor()};
  auto second = arude::net::com_prot{context.get_executor()};
  auto first_events = recorder{first, {2}};
  auto second_events = recorder{second, {2}};

  WHEN("two clients connect and each sends a message")
  {
    host.link(first);
    host.link(second);
    first.send(msg::echo, numbered(1));
    second.send(msg::echo, numbered(2));

    THEN("each gets its own echo from its own session")
    {
      REQUIRE(run_until(
        context, [&] -> bool { return first_events.message_count() == 1 && second_events.message_count() == 1; }));
      CHECK(first_events.numbers() == std::vector<std::uint32_t>{1});
      CHECK(second_events.numbers() == std::vector<std::uint32_t>{2});
      CHECK(host.opened() == 2);
      CHECK(host.host().sessions().size() == 2);
    }
  }

  WHEN("a client closes")
  {
    host.link(first);
    REQUIRE(run_until(context, [&] -> bool { return first.state() == com_state::connected; }));
    first.close();

    THEN("the host lets go of its session")
    {
      REQUIRE(run_until(context, [&] -> bool { return host.closed() == 1; }));
      CHECK(host.host().sessions().empty());
    }
  }

  WHEN("the host is destroyed with clients connected")
  {
    auto doomed = std::make_unique<echo_host>(context, arude::net::com_host_config{});
    doomed->link(first);
    REQUIRE(run_until(context, [&] -> bool { return first.state() == com_state::connected; }));
    doomed.reset();

    THEN("the clients hear it go away")
    {
      REQUIRE(run_until(context, [&] -> bool { return !first_events.closed().empty(); }));
      CHECK(first_events.closed().front().reason == arude::net::close_reason::going_away);
      CHECK(first_events.closed().front().by_peer);
    }
  }
}

SCENARIO("a com_host routes a resuming client to its session", "[net][com_host]")
{
  auto context = asio::io_context{};
  const auto config = arude::net::com_host_config{.session = quiet()};
  auto host = echo_host{context, config};
  auto client = arude::net::com_prot{context.get_executor(), quiet()};
  auto events = recorder{client, {2}};
  auto* const link = host.link(client);
  client.send(msg::echo, numbered(1));
  REQUIRE(run_until(context, [&] -> bool { return events.message_count() == 1; }));

  WHEN("the client's side dies while the host's still looks alive, and the client reconnects")
  {
    link->cut();
    REQUIRE(run_until(context, [&] -> bool { return client.state() == com_state::suspended; }));
    REQUIRE(host.host().sessions().front()->state() == com_state::connected);
    client.send(msg::echo, numbered(2));
    host.link(client);

    THEN("the host takes the session over to the new link, and nothing is lost")
    {
      REQUIRE(run_until(context, [&] -> bool { return events.message_count() == 2; }));
      CHECK(events.numbers() == std::vector<std::uint32_t>{1, 2});
      CHECK(events.connected() == std::vector{false, true});
      CHECK(host.opened() == 1);
      CHECK(host.host().sessions().size() == 1);
      CHECK(host.host().sessions().front()->stats().resumes == 1);
    }
  }

  WHEN("a client offers a token the host does not know")
  {
    auto stranger = arude::net::com_prot{context.get_executor(), quiet()};
    auto stranger_events = recorder{stranger, {2}};
    host.link(stranger);
    REQUIRE(run_until(context, [&] -> bool { return !stranger_events.connected().empty(); }));

    THEN("it gets a session of its own")
    {
      CHECK(host.opened() == 2);
      CHECK(stranger_events.connected() == std::vector{false});
    }
  }
}

SCENARIO("a com_host keeps to its session limit", "[net][com_host]")
{
  auto context = asio::io_context{};
  const auto config = arude::net::com_host_config{.session = quiet(), .max_sessions = 1};
  auto host = echo_host{context, config};
  auto first = arude::net::com_prot{context.get_executor(), quiet()};
  auto second = arude::net::com_prot{context.get_executor(), quiet()};
  auto second_events = recorder{second, {2}};
  host.link(first);
  REQUIRE(run_until(context, [&] -> bool { return first.state() == com_state::connected; }));

  WHEN("a second client arrives while the first is connected")
  {
    host.link(second);

    THEN("it is turned away as going_away")
    {
      REQUIRE(run_until(context, [&] -> bool { return !second_events.closed().empty(); }));
      CHECK(second_events.closed().front().reason == arude::net::close_reason::going_away);
      CHECK(second_events.closed().front().by_peer);
      CHECK(host.opened() == 1);
    }
  }

  WHEN("a second client arrives after the first has left")
  {
    first.close();
    REQUIRE(run_until(context, [&] -> bool { return host.host().sessions().empty(); }));
    host.link(second);

    THEN("it gets the place")
    {
      REQUIRE(run_until(context, [&] -> bool { return second.state() == com_state::connected; }));
      CHECK(host.opened() == 2);
    }
  }
}

SCENARIO("a com_host replaces a suspended session when full", "[net][com_host]")
{
  auto context = asio::io_context{};
  const auto config = arude::net::com_host_config{.session = quiet(), .max_sessions = 1};
  auto host = echo_host{context, config};
  auto first = arude::net::com_prot{context.get_executor(), quiet()};
  auto second = arude::net::com_prot{context.get_executor(), quiet()};
  auto [a, b] = arude::net::memory_io::make_pair(context.get_executor());
  auto* const first_io = a.get();
  host.host().accept(std::move(b));
  first.connect(std::move(a));
  REQUIRE(run_until(context, [&] -> bool { return first.state() == com_state::connected; }));

  WHEN("the first client's link is severed and a second client arrives")
  {
    first_io->sever();
    REQUIRE(
      run_until(context, [&] -> bool { return host.host().sessions().front()->state() == com_state::suspended; }));
    host.link(second);

    THEN("the suspended session makes way for it")
    {
      REQUIRE(run_until(context, [&] -> bool { return second.state() == com_state::connected; }));
      REQUIRE(run_until(context, [&] -> bool { return host.closed() == 1; }));
      CHECK(host.host().sessions().size() == 1);
    }
  }
}

SCENARIO("a com_host closes transports that never say HELLO", "[net][com_host]")
{
  auto context = asio::io_context{};
  auto config = arude::net::com_host_config{.session = quiet()};
  config.session.handshake_timeout = 30ms;
  auto host = echo_host{context, config};
  auto [a, b] = arude::net::memory_io::make_pair(context.get_executor());
  host.host().accept(std::move(b));

  WHEN("a peer sends garbage and nothing else")
  {
    const auto garbage = std::array{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}, std::byte{5}};
    asio::write(*a, asio::buffer(garbage));

    THEN("the host closes the transport after the handshake timeout")
    {
      const auto received = read_to_end(context, *a);
      CHECK(received.empty());
      CHECK(host.opened() == 0);
    }
  }

  WHEN("a peer offers protocol version 0 behind leftover bytes")
  {
    const auto garbage = std::array{std::byte{0xFF}, std::byte{0x00}};
    asio::write(*a, asio::buffer(garbage));
    asio::write(*a, asio::buffer(d::encode_frame(d::hello_frame{.version = 0, .max_frame = 64})));

    THEN("the host finds the HELLO and turns it away")
    {
      const auto received = read_to_end(context, *a);
      REQUIRE(received.size() > d::header_size);
      const auto header = d::decode_header(std::span{received}.first<d::header_size>());
      REQUIRE(header);
      CHECK(header->id == static_cast<std::uint16_t>(d::control_type::close));
      const auto close = d::parse_close(std::span{received}.subspan(d::header_size, header->length - d::header_size));
      REQUIRE(close);
      CHECK(close->reason == static_cast<std::uint8_t>(arude::net::close_reason::version_unsupported));
      CHECK(host.opened() == 0);
    }
  }

  WHEN("the HELLO arrives as the handshake timeout expires")
  {
    // The first read and the timer are waiting; nothing runs while the HELLO
    // is written and the timer expires, so both are ready in the same poll.
    context.poll();
    asio::write(*a, asio::buffer(d::encode_frame(d::hello_frame{.max_frame = 64})));
    std::this_thread::sleep_for(60ms);
    context.restart();
    context.poll();

    THEN("the session opens, and the expired timer leaves it alone")
    {
      REQUIRE(run_until(context, [&] -> bool { return host.opened() == 1; }));
      CHECK(host.host().sessions().size() == 1);
    }
  }

  THEN("accept refuses a null transport")
  {
    CHECK_THROWS_AS(host.host().accept(nullptr), arude::exception<>);
  }
}

#if (defined ASIO_HAS_LOCAL_SOCKETS)
SCENARIO("a com_host serves clients on a local socket", "[net][com_host]")
{
  auto context = asio::io_context{};
  const auto directory = test_helpers::temp_directory{"com_host"};
  const auto path = directory.file("service.sock");
  auto acceptor = asio::local::stream_protocol::acceptor{context};
  if(const auto ec = test_helpers::listen_local(acceptor, path); ec)
  {
    SKIP("Local sockets cannot listen here: " << ec.message());
  }
  auto host = echo_host{context, {}};

  // Every accepted socket goes to the host, as a service's listener would do.
  auto accept_next = std::function<void()>{};
  accept_next = [&acceptor, &host, &accept_next] -> void
  {
    acceptor.async_accept(
      [&host, &accept_next](const std::error_code ec, asio::local::stream_protocol::socket socket) -> void
      {
        if(!ec)
        {
          host.host().accept(std::make_unique<arude::net::socket_io>(std::move(socket)));
          accept_next();
        }
      });
  };
  accept_next();

  WHEN("two command-line clients connect, ask, and leave")
  {
    auto results = std::vector<std::uint32_t>{};
    for(auto n = std::uint32_t{0}; n < 2; ++n)
    {
      auto config = arude::net::com_prot_config{};
      config.resume = false;
      auto client = arude::net::com_prot{context.get_executor(), config};
      auto events = recorder{client, {2}};
      client.connect(arude::net::socket_io::connect_local(context.get_executor(), path));
      client.send(msg::echo, numbered(n + 10));
      REQUIRE(run_until(context, [&] -> bool { return events.message_count() == 1; }));
      results.push_back(events.numbers().front());
      client.close();
      REQUIRE(run_until(context, [&] -> bool { return client.state() == com_state::closed; }));
    }

    THEN("each got its answer, and the host let go of both sessions")
    {
      CHECK(results == std::vector<std::uint32_t>{10, 11});
      REQUIRE(run_until(context, [&] -> bool { return host.closed() == 2; }));
      CHECK(host.host().sessions().empty());
    }
  }
  acceptor.close();
}
#endif // #if (defined ASIO_HAS_LOCAL_SOCKETS)

SCENARIO("a com_host reads a HELLO however it arrives", "[net][com_host]")
{
  auto context = asio::io_context{};
  auto host = echo_host{context, {.session = quiet()}};
  auto [a, b] = arude::net::memory_io::make_pair(context.get_executor());
  host.host().accept(std::move(b));

  WHEN("a frame that looks like a HELLO but is not comes first, and the real one arrives in two pieces")
  {
    auto fake = d::encode_frame(d::hello_frame{.max_frame = 64});
    fake.at(d::header_size) = std::byte{'x'};
    // Recomputed so only the magic is wrong, not the header.
    asio::write(*a, asio::buffer(fake));
    const auto real = d::encode_frame(d::hello_frame{.max_frame = 64});
    asio::write(*a, asio::buffer(std::span{real}.first(10)));
    REQUIRE(run_until(context, [] -> bool { return false; }, 20ms) == false);
    asio::write(*a, asio::buffer(std::span{real}.subspan(10)));

    THEN("it finds the real HELLO and opens a session")
    {
      REQUIRE(run_until(context, [&] -> bool { return host.opened() == 1; }));
    }
  }

  WHEN("a message and a CLOSE come right behind the HELLO, in the same write")
  {
    auto bodies = std::vector<std::uint32_t>{};
    auto closes = std::vector<arude::net::close_info>{};
    std::ignore = host.host().sigs().on_session_opened.connect(
      [&bodies](const std::shared_ptr<arude::net::com_prot>& session) -> void
      {
        session->on_message(
          arude::net::message_id_t{9},
          [&bodies](const arude::net::received_message& message) -> void
          { bodies.push_back(com_prot_test::number_of(message.body)); });
      });
    std::ignore = host.host().sigs().on_session_closed.connect(
      [&closes](const std::shared_ptr<arude::net::com_prot>&, const arude::net::close_info& info) -> void
      { closes.push_back(info); });
    auto bytes = d::encode_frame(d::hello_frame{.max_frame = 64});
    const auto body = numbered(42);
    const auto header =
      d::encode_header({.length = static_cast<std::uint16_t>(d::header_size + body.size()), .id = 9, .seq = 0});
    bytes.insert(bytes.end(), header.begin(), header.end());
    bytes.insert(bytes.end(), body.begin(), body.end());
    const auto close = d::encode_frame(d::close_frame{.reason = 0}, 1);
    bytes.insert(bytes.end(), close.begin(), close.end());
    asio::write(*a, asio::buffer(bytes));

    THEN("the session gets both: the message is delivered, and the client's CLOSE ends it")
    {
      REQUIRE(run_until(context, [&closes] -> bool { return closes.size() == 1; }));
      CHECK(bodies == std::vector<std::uint32_t>{42});
      CHECK(closes.front().by_peer);
      CHECK(closes.front().reason == arude::net::close_reason::normal);
    }
  }

  WHEN("the transport ends before a HELLO")
  {
    a->close();

    THEN("the host lets it go and opens nothing")
    {
      REQUIRE(run_until(context, [] -> bool { return false; }, 20ms) == false);
      CHECK(host.opened() == 0);
    }
  }
}

SCENARIO("a com_host closes every session on request", "[net][com_host]")
{
  auto context = asio::io_context{};
  auto host = echo_host{context, {}};
  auto first = arude::net::com_prot{context.get_executor()};
  auto second = arude::net::com_prot{context.get_executor()};
  auto first_events = recorder{first, {}};
  auto second_events = recorder{second, {}};
  host.link(first);
  host.link(second);
  REQUIRE(run_until(
    context, [&] -> bool { return first.state() == com_state::connected && second.state() == com_state::connected; }));

  WHEN("close_all is called")
  {
    host.host().close_all();

    THEN("both clients hear the reason, and the host holds nothing")
    {
      REQUIRE(
        run_until(context, [&] -> bool { return !first_events.closed().empty() && !second_events.closed().empty(); }));
      CHECK(first_events.closed().front().reason == arude::net::close_reason::going_away);
      REQUIRE(run_until(context, [&] -> bool { return host.host().sessions().empty(); }));
    }
  }

  WHEN("the host is destroyed while a transport has not said HELLO yet")
  {
    auto doomed = std::make_unique<echo_host>(context, arude::net::com_host_config{});
    auto [a, b] = arude::net::memory_io::make_pair(context.get_executor());
    doomed->host().accept(std::move(b));
    REQUIRE(run_until(context, [] -> bool { return false; }, 10ms) == false);
    doomed.reset();

    THEN("the transport is closed")
    {
      const auto received = read_to_end(context, *a);
      CHECK(received.empty());
    }
  }
}

// NOLINTEND(bugprone-unchecked-optional-access)
