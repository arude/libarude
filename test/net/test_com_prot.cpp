///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Two com_prots talking over in-memory and socket transports: the handshake,
/// messages of every size, priorities, deadlines, closing, losing the link and
/// resuming it, and the API's own checks.
///

#include "arude/exception.hpp"
#include "arude/exception_report.hpp"
#include "arude/net/com_prot.hpp"
#include "arude/net/com_prot_types.hpp"
#include "arude/net/detail/com_frame.hpp"
#include "arude/net/memory_io.hpp"
#include "arude/net/socket_io.hpp"
#include "test/net/com_prot_harness.hpp"

#include <asio/io_context.hpp>
#include <asio/ip/address_v4.hpp>
#include <asio/ip/tcp.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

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
enum class msg : arude::net::message_id_t
{
  ping = 1,
  data = 2,
  bulk = 3,
  status = 4,
  unhandled = 900
};

///
/// A client and a host on one context, linked by a memory pair.
///
// A struct, not a class: it is the bundle every scenario reaches into, and
// keeps no invariant of its own beyond what its members keep.
struct linked_pair final
{
  ///
  /// Makes both ends, idle.
  ///
  linked_pair(const arude::net::com_prot_config& client_config, const arude::net::com_prot_config& host_config);

  ///
  /// Links them over a fresh memory pair and starts a handshake.
  ///
  auto link(std::size_t capacity = arude::net::memory_io::default_capacity) -> void;

  ///
  /// Links them and waits until both are connected.
  ///
  auto connect(std::size_t capacity = arude::net::memory_io::default_capacity) -> void;

  ///
  /// Says whether both ends are in a state.
  ///
  [[nodiscard]] auto both(com_state state) const -> bool;

  asio::io_context context;
  arude::net::com_prot client;
  arude::net::com_prot host;
  recorder client_events;
  recorder host_events;
  arude::net::memory_io* client_io = nullptr;
  arude::net::memory_io* host_io = nullptr;
};

///
///
linked_pair::linked_pair(
  const arude::net::com_prot_config& client_config, const arude::net::com_prot_config& host_config)
  : client{context.get_executor(), client_config}
  , host{context.get_executor(), host_config}
  // Parentheses: clang-format 23 garbles a braced list nested in braces here.
  , client_events(client, {1, 2, 3, 4})
  , host_events(host, {1, 2, 3, 4})
{
}

///
///
auto linked_pair::link(const std::size_t capacity) -> void
{
  auto [a, b] = arude::net::memory_io::make_pair(context.get_executor(), capacity);
  client_io = a.get();
  host_io = b.get();
  host.host(std::move(b));
  client.connect(std::move(a));
}

///
///
auto linked_pair::connect(const std::size_t capacity) -> void
{
  link(capacity);
  REQUIRE(run_until(context, [this] -> bool { return both(com_state::connected); }));
}

///
///
auto linked_pair::both(const com_state state) const -> bool
{
  return client.state() == state && host.state() == state;
}

///
/// A configuration small enough to make frames and timers easy to exercise.
///
auto small_config() -> arude::net::com_prot_config
{
  auto config = arude::net::com_prot_config{};
  config.max_frame = 64;
  config.keepalive = 0ms;
  return config;
}

} // namespace

SCENARIO("a client and a host establish a session", "[net][com_prot]")
{
  auto pair = linked_pair{{}, {}};

  WHEN("they are linked")
  {
    pair.connect();

    THEN("both are connected to a new session, with their roles")
    {
      CHECK(pair.client.role() == arude::net::com_role::client);
      CHECK(pair.host.role() == arude::net::com_role::host);
      REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.client_events.connected().size() == 1; }));
      CHECK(pair.client_events.connected() == std::vector{false});
      CHECK(pair.host_events.connected() == std::vector{false});
      CHECK(pair.client_events.states() == std::vector{com_state::handshaking, com_state::connected});
    }
  }

  WHEN("messages are sent before the session exists")
  {
    pair.client.send(msg::data, numbered(1));
    pair.host.send(msg::data, numbered(2));
    CHECK(pair.client.queued_bytes(arude::net::channel_t{0}) == 4);
    pair.connect();

    THEN("they are delivered once it does")
    {
      REQUIRE(run_until(
        pair.context,
        [&pair] -> bool { return pair.client_events.message_count() == 1 && pair.host_events.message_count() == 1; }));
      CHECK(pair.host_events.numbers() == std::vector<std::uint32_t>{1});
      CHECK(pair.client_events.numbers() == std::vector<std::uint32_t>{2});
      CHECK(pair.client.queued_bytes(arude::net::channel_t{0}) == 0);
    }
  }
}

SCENARIO("messages of every size arrive whole and in order", "[net][com_prot]")
{
  for(const auto body_crc : {true, false})
  {
    auto config = small_config();
    config.body_crc = body_crc;
    auto pair = linked_pair{config, config};
    pair.connect(256);
    INFO("body CRC " << body_crc);

    WHEN("bodies from empty to several hundred frames are sent")
    {
      const auto sizes = std::vector<std::size_t>{0, 1, 52, 53, 56, 57, 58, 100, 1000, 20000};
      auto seed = std::uint8_t{0};
      for(const auto size : sizes)
      {
        pair.client.send(msg::bulk, com_prot_test::patterned(size, seed++), {.channel = 3});
      }

      THEN("each arrives with its content, channel and id")
      {
        REQUIRE(run_until(
          pair.context, [&pair, &sizes] -> bool { return pair.host_events.message_count() == sizes.size(); }));
        const auto messages = pair.host_events.messages();
        seed = 0;
        for(auto index = std::size_t{0}; index < sizes.size(); ++index)
        {
          CHECK(messages.at(index).body == com_prot_test::patterned(sizes.at(index), seed++));
          CHECK(messages.at(index).channel == 3);
          CHECK(messages.at(index).id == static_cast<arude::net::message_id_t>(msg::bulk));
        }
        CHECK(pair.client.stats().messages_sent == sizes.size());
        CHECK(pair.host.stats().messages_received == sizes.size());
      }
    }
  }
}

SCENARIO("a higher-priority channel overtakes a large message", "[net][com_prot]")
{
  auto pair = linked_pair{small_config(), small_config()};
  pair.connect(256);

  WHEN("a large message on channel 7 is followed by a small one on channel 0")
  {
    pair.client.send(msg::bulk, numbered(7, 50000), {.channel = 7});
    pair.client.send(msg::data, numbered(0), {.channel = 0});

    THEN("the small one arrives first")
    {
      REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.host_events.message_count() == 2; }));
      CHECK(pair.host_events.numbers() == std::vector<std::uint32_t>{0, 7});
    }
  }
}

SCENARIO("a message without a handler is reported on both sides", "[net][com_prot]")
{
  auto pair = linked_pair{{}, {}};
  pair.connect();

  WHEN("the client sends an id the host does not handle")
  {
    pair.client.send(msg::unhandled, numbered(1), {.channel = 2});

    THEN("the host drops it for want of a handler, and the client hears so")
    {
      REQUIRE(run_until(
        pair.context,
        [&pair] -> bool { return !pair.client_events.dropped().empty() && !pair.host_events.dropped().empty(); }));
      const auto local = pair.host_events.dropped().front();
      CHECK(local.reason == arude::net::drop_reason::no_handler);
      CHECK(local.id == 900);
      CHECK(local.channel == 2);
      const auto remote = pair.client_events.dropped().front();
      CHECK(remote.reason == arude::net::drop_reason::peer_no_handler);
      CHECK(remote.id == 900);
      CHECK(remote.channel == 2);
    }
  }

  WHEN("a handler is installed and then removed")
  {
    pair.host.on_message(msg::unhandled, [](const arude::net::received_message&) -> void {});
    pair.host.on_message(msg::unhandled, {});
    pair.client.send(msg::unhandled, numbered(1));

    THEN("it is as if there never was one")
    {
      REQUIRE(run_until(pair.context, [&pair] -> bool { return !pair.host_events.dropped().empty(); }));
    }
  }
}

SCENARIO("a message past its deadline is not delivered", "[net][com_prot]")
{
  auto pair = linked_pair{{}, {}};

  WHEN("a message with a short deadline waits for a session longer than that")
  {
    pair.client.send(msg::data, numbered(1), {.ttl = 1ms});
    pair.client.send(msg::data, numbered(2));
    std::this_thread::sleep_for(5ms);
    pair.connect();

    THEN("the client drops it, and sends the one without a deadline")
    {
      REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.host_events.message_count() == 1; }));
      CHECK(pair.host_events.numbers() == std::vector<std::uint32_t>{2});
      REQUIRE(run_until(pair.context, [&pair] -> bool { return !pair.client_events.dropped().empty(); }));
      CHECK(pair.client_events.dropped().front().reason == arude::net::drop_reason::expired);
    }
  }

  WHEN("a channel has a default deadline and a message is sent in time")
  {
    pair.client.channel_configuration(arude::net::channel_t{1}, {.default_ttl = 5s});
    pair.client.send(msg::data, numbered(3), {.channel = 1});
    pair.connect();

    THEN("it carries the deadline and arrives")
    {
      REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.host_events.message_count() == 1; }));
      CHECK(pair.host_events.numbers() == std::vector<std::uint32_t>{3});
    }
  }
}

SCENARIO("a latest-only channel sends only the newest message of each id", "[net][com_prot]")
{
  auto pair = linked_pair{{}, {}};
  pair.client.channel_configuration(arude::net::channel_t{4}, {.policy = arude::net::channel_policy::latest_only});

  WHEN("several updates queue up before the session exists")
  {
    for(auto n = std::uint32_t{0}; n < 5; ++n)
    {
      pair.client.send(msg::status, numbered(n), {.channel = 4});
    }
    pair.client.send(msg::data, numbered(100), {.channel = 4});
    pair.connect();

    THEN("only the newest status arrives, beside the other id")
    {
      REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.host_events.message_count() == 2; }));
      CHECK(pair.host_events.numbers() == std::vector<std::uint32_t>{4, 100});
    }
  }
}

SCENARIO("a session closes on purpose", "[net][com_prot]")
{
  auto pair = linked_pair{{}, {}};
  pair.connect();

  WHEN("the client closes after queueing messages")
  {
    for(auto n = std::uint32_t{0}; n < 20; ++n)
    {
      pair.client.send(msg::data, numbered(n, 5000));
    }
    pair.client.close();

    THEN("everything queued arrives first, and both sides know who closed")
    {
      REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.both(com_state::closed); }));
      CHECK(pair.host_events.message_count() == 20);
      REQUIRE(run_until(
        pair.context,
        [&pair] -> bool { return pair.client_events.closed().size() == 1 && pair.host_events.closed().size() == 1; }));
      CHECK(pair.client_events.closed().front().reason == arude::net::close_reason::normal);
      CHECK_FALSE(pair.client_events.closed().front().by_peer);
      CHECK(pair.host_events.closed().front().reason == arude::net::close_reason::normal);
      CHECK(pair.host_events.closed().front().by_peer);
    }
  }

  WHEN("the client closes, and sends right behind the connect() that starts the next session")
  {
    pair.client.close();
    REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.both(com_state::closed); }));
    pair.link();
    pair.client.send(msg::data, numbered(7));

    THEN("the message is queued for the new session, as on a com_prot never used before")
    {
      REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.host_events.message_count() == 1; }));
      CHECK(pair.host_events.numbers() == std::vector<std::uint32_t>{7});
      CHECK(pair.client_events.dropped().empty());
    }
  }

  WHEN("the host closes at once with a reason")
  {
    pair.host.close(arude::net::close_reason::going_away, arude::net::close_mode::immediate);

    THEN("the client learns the reason")
    {
      REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.client_events.closed().size() == 1; }));
      CHECK(pair.client_events.closed().front().reason == arude::net::close_reason::going_away);
      CHECK(pair.client_events.closed().front().by_peer);
    }
  }

  WHEN("a message is sent after closing")
  {
    pair.client.close();
    REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.client.state() == com_state::closed; }));
    pair.client.send(msg::data, numbered(1));

    THEN("it is dropped as not connected")
    {
      REQUIRE(run_until(pair.context, [&pair] -> bool { return !pair.client_events.dropped().empty(); }));
      CHECK(pair.client_events.dropped().front().reason == arude::net::drop_reason::not_connected);
    }
  }

  WHEN("the client is destroyed while connected")
  {
    auto doomed = std::make_unique<arude::net::com_prot>(pair.context.get_executor());
    auto [a, b] = arude::net::memory_io::make_pair(pair.context.get_executor());
    auto other_host = arude::net::com_prot{pair.context.get_executor()};
    auto other_events = recorder{other_host, {}};
    other_host.host(std::move(b));
    doomed->connect(std::move(a));
    REQUIRE(run_until(
      pair.context,
      [&other_host, &doomed] -> bool
      { return other_host.state() == com_state::connected && doomed->state() == com_state::connected; }));
    doomed.reset();

    THEN("the host hears that it went away")
    {
      REQUIRE(run_until(pair.context, [&other_events] -> bool { return other_events.closed().size() == 1; }));
      CHECK(other_events.closed().front().reason == arude::net::close_reason::going_away);
    }
  }

  WHEN("a client is destroyed in the middle of its handshake")
  {
    auto doomed = std::make_unique<arude::net::com_prot>(pair.context.get_executor());
    auto [a, b] = arude::net::memory_io::make_pair(pair.context.get_executor());
    auto other_host = arude::net::com_prot{pair.context.get_executor()};
    auto other_events = recorder{other_host, {}};
    other_host.host(std::move(b));
    doomed->connect(std::move(a));
    REQUIRE(run_until(pair.context, [&doomed] -> bool { return doomed->state() == com_state::handshaking; }));
    doomed.reset();

    THEN("the host still hears that it went away, rather than waiting to resume it")
    {
      REQUIRE(run_until(pair.context, [&other_events] -> bool { return !other_events.closed().empty(); }));
      CHECK(other_host.state() == com_state::closed);
    }
  }

  WHEN("a closed client opens a new session")
  {
    pair.client.close();
    REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.both(com_state::closed); }));
    pair.connect();
    pair.client.send(msg::data, numbered(9));

    THEN("it works as the first did")
    {
      REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.host_events.message_count() == 1; }));
      CHECK(pair.host_events.numbers() == std::vector<std::uint32_t>{9});
    }
  }
}

SCENARIO("a client that closes during its handshake ends with its own reason", "[net][com_prot]")
{
  auto pair = linked_pair{{}, {}};
  pair.link();
  pair.client.close(arude::net::close_reason::going_away);

  THEN("the HELLO_ACK that still arrives is not taken for a protocol error")
  {
    REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.both(com_state::closed); }));
    REQUIRE(run_until(
      pair.context,
      [&pair] -> bool { return pair.client_events.closed().size() == 1 && pair.host_events.closed().size() == 1; }));
    CHECK(pair.client_events.closed().front().reason == arude::net::close_reason::going_away);
    CHECK_FALSE(pair.client_events.closed().front().by_peer);
    CHECK(pair.host_events.closed().front().reason == arude::net::close_reason::going_away);
    CHECK(pair.host_events.closed().front().by_peer);
  }
}

SCENARIO("a lost link ends a session that cannot resume", "[net][com_prot]")
{
  auto config = arude::net::com_prot_config{};
  config.resume = false;
  auto pair = linked_pair{config, {}};
  pair.connect();

  WHEN("the link is severed")
  {
    pair.client_io->sever();

    THEN("both close as link_lost")
    {
      REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.both(com_state::closed); }));
      REQUIRE(run_until(
        pair.context,
        [&pair] -> bool { return pair.client_events.closed().size() == 1 && pair.host_events.closed().size() == 1; }));
      CHECK(pair.client_events.closed().front().reason == arude::net::close_reason::link_lost);
      CHECK(pair.host_events.closed().front().reason == arude::net::close_reason::link_lost);
    }
  }
}

SCENARIO("a session survives a lost link and loses nothing", "[net][com_prot]")
{
  auto config = small_config();
  config.window = 4096;
  auto pair = linked_pair{config, config};
  pair.connect(512);

  WHEN("the link is cut in the middle of a stream and restored")
  {
    static constexpr auto total = std::uint32_t{300};
    for(auto n = std::uint32_t{0}; n < total / 2; ++n)
    {
      pair.client.send(msg::data, numbered(n, 1 + (n % 150)));
      pair.host.send(msg::data, numbered(n, 1 + (n % 150)));
    }
    REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.host_events.message_count() >= 20; }));
    pair.client_io->sever();
    REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.both(com_state::suspended); }));
    for(auto n = total / 2; n < total; ++n)
    {
      pair.client.send(msg::data, numbered(n, 1 + (n % 150)));
      pair.host.send(msg::data, numbered(n, 1 + (n % 150)));
    }
    pair.link(512);

    THEN("both resume, and every message arrives exactly once and in order")
    {
      REQUIRE(run_until(
        pair.context,
        [&pair] -> bool
        { return pair.host_events.message_count() >= total && pair.client_events.message_count() >= total; }));
      auto expected = std::vector<std::uint32_t>(total);
      for(auto n = std::uint32_t{0}; n < total; ++n)
      {
        expected.at(n) = n;
      }
      CHECK(pair.host_events.numbers() == expected);
      CHECK(pair.client_events.numbers() == expected);
      CHECK(pair.client_events.connected() == std::vector{false, true});
      CHECK(pair.host_events.connected() == std::vector{false, true});
      CHECK(pair.client.stats().resumes == 1);
      CHECK(pair.host.stats().resumes == 1);
    }
  }
}

SCENARIO("a suspended session expires after the grace period", "[net][com_prot]")
{
  auto host_config = arude::net::com_prot_config{};
  host_config.grace = 50ms;
  auto pair = linked_pair{{}, host_config};
  pair.connect();
  pair.client.send(msg::data, numbered(1));
  REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.host_events.message_count() == 1; }));

  WHEN("the link is lost and not restored in time")
  {
    pair.host_io->sever();

    THEN("both give up as session_expired, the client by the host's grace period")
    {
      REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.both(com_state::closed); }));
      REQUIRE(run_until(
        pair.context,
        [&pair] -> bool { return pair.client_events.closed().size() == 1 && pair.host_events.closed().size() == 1; }));
      CHECK(pair.client_events.closed().front().reason == arude::net::close_reason::session_expired);
      CHECK(pair.host_events.closed().front().reason == arude::net::close_reason::session_expired);
    }
  }

  WHEN("the host forgets the session and the client then tries to resume it")
  {
    // Another client takes the host while the first is away, so the token the
    // first one offers is no longer known.
    pair.client_io->sever();
    REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.both(com_state::suspended); }));
    auto stranger = arude::net::com_prot{pair.context.get_executor()};
    auto [a, b] = arude::net::memory_io::make_pair(pair.context.get_executor());
    pair.host.host(std::move(b));
    stranger.connect(std::move(a));
    REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.host.state() == com_state::connected; }));
    pair.host.close();
    REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.host.state() == com_state::closed; }));
    pair.client.send(msg::data, numbered(2));
    pair.link();

    THEN("the client starts a new session and discards what it queued for the old one")
    {
      REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.client_events.connected().size() == 2; }));
      CHECK(pair.client_events.connected() == std::vector{false, false});
      const auto dropped = pair.client_events.dropped();
      REQUIRE(dropped.size() == 1);
      CHECK(dropped.front().id == arude::net::to_message_id(msg::data));
      CHECK(dropped.front().reason == arude::net::drop_reason::session_reset);
      pair.client.send(msg::data, numbered(3));
      REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.host_events.message_count() == 2; }));
      CHECK(pair.host_events.numbers() == std::vector<std::uint32_t>{1, 3});
    }
  }
}

SCENARIO("handlers can run on an executor of their own", "[net][com_prot]")
{
  auto io = asio::io_context{};
  auto handlers = asio::io_context{};
  auto client = arude::net::com_prot{io.get_executor(), handlers.get_executor()};
  auto host = arude::net::com_prot{io.get_executor()};
  auto host_events = recorder{host, {2}};
  auto handler_thread = std::thread::id{};
  client.on_message(
    msg::data,
    [&handler_thread](const arude::net::received_message&) -> void { handler_thread = std::this_thread::get_id(); });
  auto [a, b] = arude::net::memory_io::make_pair(io.get_executor());
  host.host(std::move(b));
  client.connect(std::move(a));

  WHEN("a message arrives while the handler executor does not run")
  {
    REQUIRE(run_until(io, [&host] -> bool { return host.state() == com_state::connected; }));
    host.send(msg::data, numbered(1));
    io.run_for(20ms);

    THEN("it waits for the handler executor, and runs on its thread")
    {
      CHECK(handler_thread == std::thread::id{});
      auto runner = std::thread{[&handlers] -> void { handlers.run_for(200ms); }};
      const auto runner_id = runner.get_id();
      runner.join();
      CHECK(handler_thread == runner_id);
    }
  }
}

SCENARIO("a slow handler holds the sender back instead of growing memory", "[net][com_prot]")
{
  auto io = asio::io_context{};
  auto handlers = asio::io_context{};
  auto host_config = arude::net::com_prot_config{};
  host_config.max_pending_delivery = std::size_t{8} * 1024;
  auto client_config = arude::net::com_prot_config{};
  client_config.window = std::size_t{16} * 1024;
  auto client = arude::net::com_prot{io.get_executor(), client_config};
  auto host = arude::net::com_prot{io.get_executor(), handlers.get_executor(), host_config};
  auto host_events = recorder{host, {2}};
  auto [a, b] = arude::net::memory_io::make_pair(io.get_executor(), 4096);
  host.host(std::move(b));
  client.connect(std::move(a));
  REQUIRE(run_until(io, [&client] -> bool { return client.state() == com_state::connected; }));

  WHEN("far more is sent than the host may hold while its handlers are stalled")
  {
    static constexpr auto count = std::uint32_t{100};
    for(auto n = std::uint32_t{0}; n < count; ++n)
    {
      client.send(msg::data, numbered(n, 1000));
    }
    io.run_for(100ms);

    THEN("most of it waits on the client, and all of it arrives once the handlers run")
    {
      CHECK(client.queued_bytes(arude::net::channel_t{0}) > std::size_t{50} * 1000);
      auto runner = std::thread{
        [&handlers, &host_events] -> void
        { run_until(handlers, [&host_events] -> bool { return host_events.message_count() == count; }); }};
      REQUIRE(run_until(io, [&host_events] -> bool { return host_events.message_count() == count; }));
      runner.join();
      CHECK(host_events.numbers().back() == count - 1);
    }
  }
}

SCENARIO("keepalives measure the link", "[net][com_prot]")
{
  auto config = arude::net::com_prot_config{};
  config.keepalive = 10ms;
  auto pair = linked_pair{config, config};
  pair.connect();

  WHEN("the session idles for a few intervals")
  {
    REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.client.stats().round_trip.count() > 0; }));

    THEN("both stay connected and have a round trip")
    {
      CHECK(pair.both(com_state::connected));
      CHECK(pair.client.stats().bytes_sent > 0);
      CHECK(pair.client.stats().bytes_received > 0);
    }
  }
}

SCENARIO("a write that outlasts a keepalive interval leaves the timer at its pace", "[net][com_prot]")
{
  auto context = asio::io_context{};
  auto config = arude::net::com_prot_config{};
  // Three silent intervals end a session, so the interval is long enough that a
  // test runner stalling for a moment does not look like a peer gone quiet.
  config.keepalive = 100ms;
  auto client = arude::net::com_prot{context.get_executor(), config};
  auto [a, b] = arude::net::memory_io::make_pair(context.get_executor());
  client.connect(std::move(a));
  // A peer that answers the HELLO and then shows it is alive every 25 ms, but
  // never reads again, so a large write to it stays in progress. What it throws
  // is kept for the checks: an exception leaving a thread would end the process.
  auto peer = com_prot_test::raw_peer{*b};
  auto peer_error = std::string{};
  auto alive = std::jthread{
    [&peer, &peer_error](const std::stop_token& stop) -> void
    {
      try
      {
        std::ignore = peer.accept_client();
        for(auto nonce = std::uint32_t{0}; !stop.stop_requested(); ++nonce)
        {
          std::this_thread::sleep_for(25ms);
          peer.write(arude::net::detail::encode_frame(arude::net::detail::ping_frame{.nonce = nonce}, 0));
        }
      }
      catch(...)
      {
        peer_error = arude::exception_report();
      }
    }};
  REQUIRE(run_until(context, [&client] -> bool { return client.state() == com_state::connected; }));

  WHEN("a message larger than the link holds is being written for many intervals")
  {
    client.send(msg::bulk, numbered(1, std::size_t{200} * 1024));
    auto handlers = std::size_t{0};
    const auto until = std::chrono::steady_clock::now() + 600ms;
    while(std::chrono::steady_clock::now() < until)
    {
      handlers += context.run_one_for(5ms);
    }
    alive.request_stop();
    alive.join();

    THEN("the context runs the peer's frames and a timer per interval, not one every millisecond")
    {
      // About 24 reads and 6 timers; the timer used to add some 500 more.
      INFO("handlers: " << handlers << ", peer: " << peer_error);
      CHECK(peer_error.empty());
      CHECK(handlers < 150);
      CHECK(client.state() == com_state::connected);
    }
  }
}

SCENARIO("a com_prot session runs over TCP", "[net][com_prot]")
{
  auto context = asio::io_context{};
  auto acceptor = asio::ip::tcp::acceptor{
    context, {asio::ip::address_v4::loopback(), 0}
  };
  auto accepted = asio::ip::tcp::socket{context};
  acceptor.async_accept(accepted, [](std::error_code) -> void {});
  auto client_io = arude::net::socket_io::connect_tcp(
    context.get_executor(), "127.0.0.1", std::to_string(acceptor.local_endpoint().port()));
  REQUIRE(run_until(context, [&accepted] -> bool { return accepted.is_open(); }));

  auto client = arude::net::com_prot{context.get_executor()};
  auto host = arude::net::com_prot{context.get_executor()};
  auto host_events = recorder{host, {2}};
  host.host(std::make_unique<arude::net::socket_io>(std::move(accepted)));
  client.connect(std::move(client_io));

  WHEN("a megabyte is sent")
  {
    client.send(msg::data, com_prot_test::patterned(1 << 20, 3));

    THEN("it arrives intact")
    {
      REQUIRE(run_until(context, [&host_events] -> bool { return host_events.message_count() == 1; }));
      CHECK(host_events.messages().front().body == com_prot_test::patterned(1 << 20, 3));
    }
  }
}

SCENARIO("com_prot refuses what it cannot do", "[net][com_prot]")
{
  auto context = asio::io_context{};
  auto prot = arude::net::com_prot{context.get_executor()};

  THEN("ids, channels and missing transports are checked at the call")
  {
    CHECK_THROWS_AS(prot.send(arude::net::message_id_t{1024}, {}), arude::exception<>);
    CHECK_THROWS_AS(prot.send(msg::data, {}, {.channel = 8}), arude::exception<>);
    CHECK_THROWS_AS(prot.on_message(arude::net::message_id_t{2000}, {}), arude::exception<>);
    CHECK_THROWS_AS(prot.channel_configuration(arude::net::channel_t{8}, {}), arude::exception<>);
    CHECK_THROWS_AS(std::ignore = prot.queued_bytes(arude::net::channel_t{9}), arude::exception<>);
    CHECK_THROWS_AS(prot.connect(nullptr), arude::exception<>);
    CHECK(prot.state() == com_state::idle);
    CHECK(prot.role() == arude::net::com_role::none);
  }

  WHEN("a client is asked to host, or to connect twice")
  {
    auto [a, b] = arude::net::memory_io::make_pair(context.get_executor());
    auto [c, d] = arude::net::memory_io::make_pair(context.get_executor());
    prot.connect(std::move(a));
    run_until(context, [&prot] -> bool { return prot.state() == com_state::handshaking; });

    THEN("both are refused")
    {
      CHECK_THROWS_AS(prot.host(std::move(c)), arude::exception<>);
      CHECK_THROWS_AS(prot.connect(std::move(d)), arude::exception<>);
    }
  }
}

SCENARIO("a reliable channel that overflows ends the session rather than lose a message", "[net][com_prot]")
{
  auto config = arude::net::com_prot_config{};
  config.channels.at(0).max_queued_bytes = 100;
  auto pair = linked_pair{config, {}};

  WHEN("more is queued than the channel holds")
  {
    pair.client.send(msg::data, numbered(1, 60));
    pair.client.send(msg::data, numbered(2, 60));

    THEN("the session closes as queue_overflow, and both messages are reported: the one too many, and the one queued")
    {
      REQUIRE(run_until(pair.context, [&pair] -> bool { return !pair.client_events.closed().empty(); }));
      CHECK(pair.client_events.closed().front().reason == arude::net::close_reason::queue_overflow);
      const auto dropped = pair.client_events.dropped();
      REQUIRE(dropped.size() == 2);
      CHECK(dropped.at(0).reason == arude::net::drop_reason::queue_overflow);
      CHECK(dropped.at(1).reason == arude::net::drop_reason::not_connected);
    }
  }
}

SCENARIO("a message larger than the peer accepts is dropped by the sender", "[net][com_prot]")
{
  auto host_config = arude::net::com_prot_config{};
  host_config.max_message = 100;
  auto pair = linked_pair{{}, host_config};
  pair.connect();

  WHEN("the client sends one too large, then one that fits")
  {
    pair.client.send(msg::data, numbered(1, 200));
    pair.client.send(msg::data, numbered(2, 100));

    THEN("the first is dropped as too_large and the second arrives")
    {
      REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.host_events.message_count() == 1; }));
      CHECK(pair.host_events.numbers() == std::vector<std::uint32_t>{2});
      REQUIRE(run_until(pair.context, [&pair] -> bool { return !pair.client_events.dropped().empty(); }));
      CHECK(pair.client_events.dropped().front().reason == arude::net::drop_reason::too_large);
      CHECK(pair.both(com_state::connected));
    }
  }
}

SCENARIO("handlers may throw, and may destroy their own com_prot", "[net][com_prot]")
{
  auto context = asio::io_context{};
  auto host = arude::net::com_prot{context.get_executor()};
  auto client = std::make_unique<arude::net::com_prot>(context.get_executor());
  auto host_events = recorder{host, {2}};
  auto [a, b] = arude::net::memory_io::make_pair(context.get_executor());
  host.host(std::move(b));
  client->connect(std::move(a));
  REQUIRE(run_until(context, [&] -> bool { return host.state() == com_state::connected; }));

  WHEN("a handler throws")
  {
    host.on_message(
      msg::ping, [](const arude::net::received_message&) -> void { throw std::runtime_error{"handler failure"}; });
    client->send(msg::ping, numbered(1));
    client->send(msg::data, numbered(2));

    THEN("the exception goes no further, and the next message is delivered")
    {
      REQUIRE(run_until(context, [&] -> bool { return host_events.message_count() == 1; }));
      CHECK(host_events.numbers() == std::vector<std::uint32_t>{2});
    }
  }

  WHEN("a handler destroys the com_prot it belongs to")
  {
    auto calls = 0;
    client->on_message(
      msg::data,
      [&client, &calls](const arude::net::received_message&) -> void
      {
        ++calls;
        client.reset();
      });
    host.send(msg::data, numbered(1));
    host.send(msg::data, numbered(2));

    THEN("it returns, nothing more is delivered, and the host hears the client go")
    {
      REQUIRE(run_until(context, [&] -> bool { return !host_events.closed().empty(); }));
      CHECK(calls == 1);
      CHECK(client == nullptr);
      CHECK(host_events.closed().front().reason == arude::net::close_reason::going_away);
    }
  }
}

SCENARIO("a burst of messages is delivered in order across handler turns", "[net][com_prot]")
{
  auto io = asio::io_context{};
  auto handlers = asio::io_context{};
  auto client = arude::net::com_prot{io.get_executor()};
  auto host = arude::net::com_prot{io.get_executor(), handlers.get_executor()};
  auto host_events = recorder{host, {2}};
  auto [a, b] = arude::net::memory_io::make_pair(io.get_executor());
  host.host(std::move(b));
  client.connect(std::move(a));
  REQUIRE(run_until(io, [&] -> bool { return client.state() == com_state::connected; }));

  WHEN("two hundred messages arrive before the handler executor runs")
  {
    static constexpr auto count = std::uint32_t{200};
    for(auto n = std::uint32_t{0}; n < count; ++n)
    {
      client.send(msg::data, numbered(n));
    }
    REQUIRE(run_until(io, [&] -> bool { return host.stats().messages_received == count; }));

    THEN("they all arrive, in order, once it runs")
    {
      REQUIRE(run_until(handlers, [&] -> bool { return host_events.message_count() == count; }));
      const auto numbers = host_events.numbers();
      CHECK(std::ranges::is_sorted(numbers));
      CHECK(numbers.back() == count - 1);
    }
  }
}

SCENARIO("closing waits for what is queued, unless told not to", "[net][com_prot]")
{
  auto config = arude::net::com_prot_config{};
  config.window = 4096;
  auto pair = linked_pair{config, {}};
  pair.connect();
  for(auto n = std::uint32_t{0}; n < 50; ++n)
  {
    pair.client.send(msg::data, numbered(n, 2000));
  }

  WHEN("the client closes with flushing")
  {
    pair.client.close();

    THEN("everything arrives before the session ends")
    {
      REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.both(com_state::closed); }));
      CHECK(pair.host_events.message_count() == 50);
    }
  }

  WHEN("a flushing close is overtaken by an immediate one")
  {
    pair.client.close();
    pair.client.close(arude::net::close_reason::going_away, arude::net::close_mode::immediate);

    THEN("the session ends at once, with the second reason")
    {
      REQUIRE(run_until(pair.context, [&pair] -> bool { return !pair.host_events.closed().empty(); }));
      CHECK(pair.host_events.closed().front().reason == arude::net::close_reason::going_away);
      CHECK(pair.host_events.message_count() < 50);
    }
  }
}

SCENARIO("a host closed before any client arrives just ends", "[net][com_prot]")
{
  auto pair = linked_pair{{}, {}};
  auto [a, b] = arude::net::memory_io::make_pair(pair.context.get_executor());
  pair.host.host(std::move(b));
  REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.host.state() == com_state::handshaking; }));
  pair.host.close();

  THEN("it is closed, and the transport with it")
  {
    REQUIRE(run_until(pair.context, [&pair] -> bool { return !pair.host_events.closed().empty(); }));
    CHECK(pair.host.state() == com_state::closed);
    CHECK(pair.host_events.closed().front().reason == arude::net::close_reason::normal);
  }
}

SCENARIO("a resume that fails leaves the session suspended for another try", "[net][com_prot]")
{
  auto pair = linked_pair{{}, {}};
  pair.connect();
  pair.client.send(msg::data, numbered(1));
  REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.host_events.message_count() == 1; }));
  pair.client_io->sever();
  REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.both(com_state::suspended); }));

  WHEN("the client reconnects to something that hangs up at once, and then to the host")
  {
    auto [dead, dead_peer] = arude::net::memory_io::make_pair(pair.context.get_executor());
    dead_peer->close();
    pair.client.connect(std::move(dead));
    REQUIRE(run_until(
      pair.context,
      [&pair] -> bool
      {
        return pair.client_events.states().back() == com_state::suspended && pair.client_events.states().size() >= 5;
      }));
    pair.client.send(msg::data, numbered(2));
    pair.link();

    THEN("the second attempt resumes the session")
    {
      REQUIRE(run_until(pair.context, [&pair] -> bool { return pair.host_events.message_count() == 2; }));
      CHECK(pair.host_events.numbers() == std::vector<std::uint32_t>{1, 2});
      CHECK(pair.client_events.connected() == std::vector{false, true});
    }
  }
}
