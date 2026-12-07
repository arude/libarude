///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// A com_prot against a peer that writes the wire format by hand: what it does
/// with malformed, unexpected and edge-case frames, and what it puts on the
/// wire itself.
///

#include "arude/net/com_prot.hpp"
#include "arude/net/com_prot_types.hpp"
#include "arude/net/detail/com_frame.hpp"
#include "arude/net/detail/crc.hpp"
#include "arude/net/memory_io.hpp"
#include "test/net/com_prot_harness.hpp"

#include <asio/executor_work_guard.hpp>
#include <asio/io_context.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <span>
#include <thread>
#include <utility>
#include <vector>

// NOLINTBEGIN(bugprone-unchecked-optional-access): each optional is REQUIREd first, which tidy cannot see.

namespace
{

using namespace std::chrono_literals;
namespace d = arude::net::detail;
using arude::net::close_reason;
using arude::net::com_state;
using com_prot_test::numbered;
using com_prot_test::recorder;
using com_prot_test::wait_until;

///
/// A com_prot on a context running on its own thread, and the raw end of its link.
///
class wire_fixture final
{
public: // Structors
  ///
  /// Starts the context and makes the com_prot, idle.
  /// \param config The com_prot's configuration.
  /// \param capacity Bytes each direction of the link holds before a writer waits.
  ///
  explicit wire_fixture(
    const arude::net::com_prot_config& config = quiet(),
    std::size_t capacity = arude::net::memory_io::default_capacity);

  ///
  /// Severs the link so a blocked raw read returns, then stops the context.
  ///
  ~wire_fixture();

  wire_fixture(const wire_fixture&) = delete;
  wire_fixture(wire_fixture&&) = delete;

public: // Operators
  auto operator=(const wire_fixture&) -> wire_fixture& = delete;
  auto operator=(wire_fixture&&) -> wire_fixture& = delete;

public: // Methods
  ///
  /// A configuration without keepalives or the body CRC, so frames are predictable.
  ///
  static auto quiet() -> arude::net::com_prot_config;

  ///
  /// Makes the com_prot a client over the link.
  ///
  auto connect() -> void;

  ///
  /// Makes the com_prot a host over the link.
  ///
  auto host() -> void;

  ///
  /// Returns the com_prot under test.
  ///
  [[nodiscard]] auto prot() -> arude::net::com_prot&;

  ///
  /// Returns what the com_prot reported.
  ///
  [[nodiscard]] auto events() -> recorder&;

  ///
  /// Returns the raw peer on the other end.
  ///
  [[nodiscard]] auto peer() -> com_prot_test::raw_peer&;

  ///
  /// Closes the raw end, as a peer hanging up would.
  ///
  auto close_peer() const -> void;

  ///
  /// Waits for the session to close and returns how.
  ///
  auto closed_reason() -> std::optional<close_reason>;

private: // Variables
  asio::io_context context_;
  asio::executor_work_guard<asio::io_context::executor_type> work_{context_.get_executor()};
  arude::net::com_prot prot_;
  recorder events_;
  arude::net::memory_io::pair_t ends_;
  com_prot_test::raw_peer peer_;
  std::thread runner_;
};

///
///
wire_fixture::wire_fixture(const arude::net::com_prot_config& config, const std::size_t capacity)
  : prot_{context_.get_executor(), config}
  , events_{prot_, {2}}
  , ends_{arude::net::memory_io::make_pair(context_.get_executor(), capacity)}
  , peer_{*ends_.second}
  , runner_{[this] -> void { context_.run(); }}
{
}

///
///
wire_fixture::~wire_fixture()
{
  ends_.second->sever();
  work_.reset();
  prot_.close(close_reason::normal, arude::net::close_mode::immediate);
  wait_until([this] -> bool { return prot_.state() == com_state::closed || prot_.state() == com_state::idle; }, 3s);
  context_.stop();
  runner_.join();
}

///
///
auto wire_fixture::quiet() -> arude::net::com_prot_config
{
  auto config = arude::net::com_prot_config{};
  config.keepalive = 0ms;
  config.body_crc = false;
  config.handshake_timeout = 2s;
  // The raw peer never closes its end after a CLOSE, so waiting for it is
  // only ever this long.
  config.close_timeout = 50ms;
  return config;
}

///
///
auto wire_fixture::connect() -> void
{
  prot_.connect(std::move(ends_.first));
}

///
///
auto wire_fixture::host() -> void
{
  prot_.host(std::move(ends_.first));
}

///
///
auto wire_fixture::prot() -> arude::net::com_prot&
{
  return prot_;
}

///
///
auto wire_fixture::events() -> recorder&
{
  return events_;
}

///
///
auto wire_fixture::peer() -> com_prot_test::raw_peer&
{
  return peer_;
}

///
///
auto wire_fixture::close_peer() const -> void
{
  ends_.second->close();
}

///
///
auto wire_fixture::closed_reason() -> std::optional<close_reason>
{
  if(!wait_until([this] -> bool { return !events_.closed().empty(); }))
  {
    return std::nullopt;
  }
  return events_.closed().front().reason;
}

///
/// Bytes of an integer, for payloads written by hand.
///
auto u32_bytes(const std::uint32_t value) -> std::array<std::byte, 4>
{
  return d::encode_u32(value);
}

} // namespace

SCENARIO("a client's HELLO says what it offers", "[net][com_prot][wire]")
{
  auto config = wire_fixture::quiet();
  config.body_crc = true;
  config.max_frame = 1000;
  config.keepalive = 1234ms;
  auto fixture = wire_fixture{config};
  fixture.connect();

  WHEN("the raw host reads it")
  {
    const auto hello = fixture.peer().accept_client();

    THEN("it carries the version, capabilities, a zero token and the limits")
    {
      REQUIRE(hello);
      CHECK(hello->version == d::protocol_version);
      CHECK(hello->capabilities == (d::capability_resume | d::capability_body_crc));
      CHECK(hello->token == d::session_token_t{});
      CHECK(hello->rx_frames == 0);
      CHECK(hello->max_frame == 1000);
      CHECK(hello->max_message == config.max_message);
      CHECK(hello->keepalive_ms == 1234);
      CHECK(wait_until([&fixture] -> bool { return fixture.prot().state() == com_state::connected; }));
    }
  }
}

SCENARIO("a client finds the HELLO_ACK behind leftover bytes", "[net][com_prot][wire]")
{
  auto fixture = wire_fixture{};
  fixture.connect();

  WHEN("garbage precedes the answer")
  {
    REQUIRE(fixture.peer().read_control(d::control_type::hello));
    const auto garbage =
      std::array{std::byte{0xFF}, std::byte{0x13}, std::byte{0x37}, std::byte{0x00}, std::byte{0x42}};
    fixture.peer().write(garbage);
    fixture.peer().write(d::encode_frame(d::hello_ack_frame{.max_frame = 64, .max_message = 100}));

    THEN("it hunts past it and connects")
    {
      CHECK(wait_until([&fixture] -> bool { return fixture.prot().state() == com_state::connected; }));
    }
  }
}

SCENARIO("a handshake that goes wrong ends the session", "[net][com_prot][wire]")
{
  auto config = wire_fixture::quiet();
  config.handshake_timeout = 50ms;
  auto fixture = wire_fixture{config};

  WHEN("the host never answers")
  {
    fixture.connect();

    THEN("the client gives up as handshake_failed")
    {
      CHECK(fixture.closed_reason() == close_reason::handshake_failed);
    }
  }

  WHEN("the host answers with DATA")
  {
    fixture.connect();
    REQUIRE(fixture.peer().read_control(d::control_type::hello));
    fixture.peer().write_data({.id = 2}, numbered(1));

    THEN("the client gives up as handshake_failed")
    {
      CHECK(fixture.closed_reason() == close_reason::handshake_failed);
    }
  }

  WHEN("the host refuses the version")
  {
    fixture.connect();
    REQUIRE(fixture.peer().read_control(d::control_type::hello));
    fixture.peer().write(d::encode_frame(d::close_frame{.reason = 3, .text = "too old"}, 0));

    THEN("the client closes with the host's reason")
    {
      CHECK(fixture.closed_reason() == close_reason::version_unsupported);
      CHECK(fixture.events().closed().front().by_peer);
      CHECK(fixture.events().closed().front().text == "too old");
    }
  }

  WHEN("the host closes with a reason this version has no name for")
  {
    fixture.connect();
    REQUIRE(fixture.peer().read_control(d::control_type::hello));
    fixture.peer().write(d::encode_frame(d::close_frame{.reason = 9, .text = "from later"}, 0));

    THEN("the client closes as unknown, and keeps the number")
    {
      CHECK(fixture.closed_reason() == close_reason::unknown);
      CHECK(fixture.events().closed().front().by_peer);
      CHECK(fixture.events().closed().front().text == "reason 9: from later");
    }
  }

  WHEN("a HELLO_ACK announces a frame limit below the minimum")
  {
    fixture.connect();
    REQUIRE(fixture.peer().read_control(d::control_type::hello));
    fixture.peer().write(d::encode_frame(d::hello_ack_frame{.max_frame = 10}));

    THEN("the client gives up as handshake_failed")
    {
      CHECK(fixture.closed_reason() == close_reason::handshake_failed);
    }
  }
}

SCENARIO("a host checks the HELLO", "[net][com_prot][wire]")
{
  auto fixture = wire_fixture{};
  fixture.host();

  WHEN("a client offers version 0")
  {
    const auto answer = [&fixture] -> std::optional<com_prot_test::raw_frame>
    {
      fixture.peer().write(d::encode_frame(d::hello_frame{.version = 0, .max_frame = 64}));
      return fixture.peer().read_control(d::control_type::close);
    }();

    THEN("the host answers CLOSE version_unsupported")
    {
      REQUIRE(answer);
      const auto frame = d::parse_close(answer->payload);
      REQUIRE(frame);
      CHECK(frame->reason == static_cast<std::uint8_t>(close_reason::version_unsupported));
      CHECK(fixture.closed_reason() == close_reason::version_unsupported);
    }
  }

  WHEN("a client offers a later version and unknown capabilities")
  {
    fixture.peer().write(
      d::encode_frame(d::hello_frame{.version = 9, .capabilities = 0xFFFFFFF0, .max_frame = 64, .max_message = 10}));
    const auto frame = fixture.peer().read_control(d::control_type::hello_ack);

    THEN("the host settles on its own version and no capabilities, and issues no token")
    {
      REQUIRE(frame);
      const auto ack = d::parse_hello_ack(frame->payload);
      REQUIRE(ack);
      CHECK(ack->version == d::protocol_version);
      CHECK(ack->capabilities == 0);
      CHECK(ack->token == d::session_token_t{});
      CHECK_FALSE(ack->resumed);
      CHECK(ack->grace_ms == 10000);
    }
  }

  WHEN("a client offers to resume")
  {
    const auto ack = fixture.peer().connect_to_host();
    REQUIRE(ack);
    fixture.peer().write(d::encode_frame(d::hello_frame{.capabilities = d::capability_resume, .max_frame = 64}));

    THEN("a second HELLO in the established session is a protocol error")
    {
      CHECK(fixture.closed_reason() == close_reason::protocol_error);
    }
  }

  WHEN("the client's first frame is not a HELLO")
  {
    fixture.peer().write(d::encode_frame(d::ack_frame{}, 0));

    THEN("the host gives up as handshake_failed")
    {
      CHECK(fixture.closed_reason() == close_reason::handshake_failed);
    }
  }
}

SCENARIO("a host issues a token when the client can resume", "[net][com_prot][wire]")
{
  auto fixture = wire_fixture{};
  fixture.host();
  fixture.peer().write(d::encode_frame(d::hello_frame{.capabilities = d::capability_resume, .max_frame = 64}));
  const auto frame = fixture.peer().read_control(d::control_type::hello_ack);
  REQUIRE(frame);
  const auto ack = d::parse_hello_ack(frame->payload);
  REQUIRE(ack);

  THEN("the token is nonzero and resume is agreed")
  {
    CHECK(ack->capabilities == d::capability_resume);
    CHECK(ack->token != d::session_token_t{});
  }
}

SCENARIO("a session refuses malformed frames", "[net][com_prot][wire]")
{
  auto fixture = wire_fixture{};
  fixture.connect();
  REQUIRE(fixture.peer().accept_client());
  REQUIRE(wait_until([&fixture] -> bool { return fixture.prot().state() == com_state::connected; }));

  WHEN("a header fails its CRC")
  {
    auto header = d::encode_header({.length = 8, .id = 2});
    header.back() ^= std::byte{1};
    fixture.peer().write(header);
    fixture.peer().write(std::array{std::byte{0}});

    THEN("the session closes as a protocol error, telling the peer")
    {
      const auto close = fixture.peer().read_control(d::control_type::close);
      REQUIRE(close);
      CHECK(d::parse_close(close->payload)->reason == static_cast<std::uint8_t>(close_reason::protocol_error));
      CHECK(fixture.closed_reason() == close_reason::protocol_error);
    }
  }

  WHEN("more bad bytes follow while the CLOSE waits behind a write in progress")
  {
    // More than the link holds, so the write is still going once its first frame is read.
    fixture.prot().send(arude::net::message_id_t{2}, std::vector<std::byte>(std::size_t{200} * 1024));
    REQUIRE(fixture.peer().read_frame());
    const auto bad = std::vector<std::byte>(16, std::byte{0x55});
    const auto before = fixture.prot().stats().bytes_received;
    fixture.peer().write(bad);
    REQUIRE(wait_until([&fixture] -> bool { return fixture.prot().state() == com_state::closing; }));
    fixture.peer().write(bad);
    REQUIRE(wait_until([&fixture, before] -> bool { return fixture.prot().stats().bytes_received == before + 32; }));

    THEN("the CLOSE still goes out once the write is through, and the session ends")
    {
      // On another thread, so that a CLOSE that never comes fails the test rather than hangs it.
      auto close = std::async(
        std::launch::async,
        [&fixture] -> std::optional<com_prot_test::raw_frame>
        { return fixture.peer().read_control(d::control_type::close); });
      if(close.wait_for(5s) != std::future_status::ready)
      {
        fixture.close_peer();
      }
      const auto frame = close.get();
      REQUIRE(frame);
      CHECK(d::parse_close(frame->payload)->reason == static_cast<std::uint8_t>(close_reason::protocol_error));
      CHECK(fixture.closed_reason() == close_reason::protocol_error);
    }
  }

  WHEN("the peer closes with a reason that only ever arises locally")
  {
    fixture.peer().write(
      d::encode_frame(d::close_frame{.reason = static_cast<std::uint8_t>(close_reason::session_expired)}, 0));

    THEN("it is not taken at its word: the close is by the peer, for a reason unknown")
    {
      CHECK(fixture.closed_reason() == close_reason::unknown);
      CHECK(fixture.events().closed().front().by_peer);
      CHECK(fixture.events().closed().front().text == "reason 65");
    }
  }

  WHEN("a DATA frame skips a sequence number")
  {
    fixture.peer().write_data({.id = 2, .seq = 1}, numbered(1));

    THEN("it is a protocol error")
    {
      CHECK(fixture.closed_reason() == close_reason::protocol_error);
    }
  }

  WHEN("a control frame carries the wrong sequence number")
  {
    fixture.peer().write(d::encode_frame(d::ack_frame{}, 5));

    THEN("it is a protocol error")
    {
      CHECK(fixture.closed_reason() == close_reason::protocol_error);
    }
  }

  WHEN("a frame claims compression")
  {
    fixture.peer().write_data({.id = 2, .compressed = true}, numbered(1));

    THEN("it is a protocol error")
    {
      CHECK(fixture.closed_reason() == close_reason::protocol_error);
    }
  }

  WHEN("a continuation frame changes its message id")
  {
    fixture.peer().write_data({.id = 2, .last = false, .seq = 0}, numbered(1));
    fixture.peer().write_data({.id = 3, .last = true, .seq = 1}, numbered(2));

    THEN("it is a protocol error")
    {
      CHECK(fixture.closed_reason() == close_reason::protocol_error);
    }
  }

  WHEN("an ACK covers frames that were never sent")
  {
    fixture.peer().write(d::encode_frame(d::ack_frame{.rx_frames = 3}, 0));

    THEN("it is a protocol error")
    {
      CHECK(fixture.closed_reason() == close_reason::protocol_error);
    }
  }

  WHEN("a control frame is too short for its type")
  {
    const auto header = d::frame_header{.length = d::header_size + 1, .control = true, .id = 2};
    fixture.peer().write(d::encode_header(header));
    fixture.peer().write(std::array{std::byte{0}});

    THEN("it is a protocol error")
    {
      CHECK(fixture.closed_reason() == close_reason::protocol_error);
    }
  }

  WHEN("a first frame is too short for its deadline")
  {
    fixture.peer().write_data({.id = 2, .ttl = true}, std::array{std::byte{0}});

    THEN("it is a protocol error")
    {
      CHECK(fixture.closed_reason() == close_reason::protocol_error);
    }
  }

  WHEN("a message grows past the limit")
  {
    auto config = wire_fixture::quiet();
    config.max_message = 100;
    auto small = wire_fixture{config};
    small.connect();
    REQUIRE(small.peer().accept_client());
    small.peer().write_data({.id = 2, .last = false, .seq = 0}, std::vector<std::byte>(60));
    small.peer().write_data({.id = 2, .last = true, .seq = 1}, std::vector<std::byte>(60));

    THEN("the session closes as message_too_large")
    {
      CHECK(small.closed_reason() == close_reason::message_too_large);
    }
  }

  WHEN("this side's frame limit is below what the peer accepts")
  {
    auto config = wire_fixture::quiet();
    config.max_frame = 100;
    auto small = wire_fixture{config};
    small.connect();
    REQUIRE(small.peer().accept_client());
    small.prot().send(arude::net::message_id_t{2}, std::vector<std::byte>(1000));

    THEN("it sends frames no larger than its own limit either")
    {
      auto received = std::size_t{0};
      auto largest = std::size_t{0};
      while(received < 1000)
      {
        const auto frame = small.peer().read_frame();
        REQUIRE(frame);
        REQUIRE_FALSE(frame->header.control);
        received += frame->payload.size();
        largest = std::max(largest, std::size_t{frame->header.length});
      }
      CHECK(largest == 100);
    }
  }

  WHEN("a frame is larger than this side accepts")
  {
    auto config = wire_fixture::quiet();
    config.max_frame = 100;
    auto small = wire_fixture{config};
    small.connect();
    REQUIRE(small.peer().accept_client());
    small.peer().write_data({.id = 2}, std::vector<std::byte>(200));

    THEN("it is a protocol error")
    {
      CHECK(small.closed_reason() == close_reason::protocol_error);
    }
  }
}

SCENARIO("a session takes what the format allows", "[net][com_prot][wire]")
{
  auto fixture = wire_fixture{};
  fixture.connect();
  REQUIRE(fixture.peer().accept_client());
  REQUIRE(wait_until([&fixture] -> bool { return fixture.prot().state() == com_state::connected; }));

  WHEN("an unknown control type arrives, then a message")
  {
    const auto header = d::frame_header{.length = d::header_size + 2, .control = true, .id = 77};
    fixture.peer().write(d::encode_header(header));
    fixture.peer().write(std::array{std::byte{1}, std::byte{2}});
    fixture.peer().write_data({.id = 2}, numbered(5));

    THEN("the unknown frame is ignored and the message delivered")
    {
      REQUIRE(wait_until([&fixture] -> bool { return fixture.events().message_count() == 1; }));
      CHECK(fixture.events().numbers().front() == 5);
    }
  }

  WHEN("a message is aborted halfway and another follows on the same channel")
  {
    fixture.peer().write_data({.id = 2, .last = false, .channel = 1, .seq = 0}, numbered(1));
    fixture.peer().write_data({.id = 2, .last = true, .channel = 1, .seq = 1}, {});
    fixture.peer().write_data({.id = 2, .last = true, .channel = 1, .seq = 2}, numbered(2));

    THEN("only the second arrives")
    {
      REQUIRE(wait_until([&fixture] -> bool { return fixture.events().message_count() == 1; }));
      CHECK(fixture.events().numbers() == std::vector<std::uint32_t>{2});
    }
  }

  WHEN("frames of two channels interleave")
  {
    fixture.peer().write_data({.id = 2, .last = false, .channel = 5, .seq = 0}, numbered(50));
    fixture.peer().write_data({.id = 2, .last = true, .channel = 0, .seq = 1}, numbered(0));
    fixture.peer().write_data({.id = 2, .last = true, .channel = 5, .seq = 2}, std::array{std::byte{9}});

    THEN("each message is reassembled on its own channel")
    {
      REQUIRE(wait_until([&fixture] -> bool { return fixture.events().message_count() == 2; }));
      const auto messages = fixture.events().messages();
      CHECK(messages.at(0).channel == 0);
      CHECK(messages.at(1).channel == 5);
      CHECK(messages.at(1).body.size() == 5);
    }
  }

  WHEN("a message arrives with no time left")
  {
    auto payload = std::vector<std::byte>{};
    const auto ttl = u32_bytes(0);
    payload.insert(payload.end(), ttl.begin(), ttl.end());
    const auto body = numbered(1);
    payload.insert(payload.end(), body.begin(), body.end());
    fixture.peer().write_data({.id = 2, .channel = 3, .ttl = true}, payload);

    THEN("it is dropped, and the peer is told it expired")
    {
      const auto error = fixture.peer().read_control(d::control_type::error);
      REQUIRE(error);
      const auto frame = d::parse_error(error->payload);
      REQUIRE(frame);
      CHECK(frame->code == d::error_expired);
      CHECK(frame->channel == 3);
      CHECK(frame->id == 2);
      REQUIRE(wait_until([&fixture] -> bool { return !fixture.events().dropped().empty(); }));
      CHECK(fixture.events().dropped().front().reason == arude::net::drop_reason::expired_on_arrival);
      CHECK(fixture.events().message_count() == 0);
    }
  }

  WHEN("the peer reports errors about messages")
  {
    fixture.peer().write(d::encode_frame(d::error_frame{.code = d::error_expired, .channel = 1, .id = 7}, 0));
    fixture.peer().write(d::encode_frame(d::error_frame{.code = 99, .channel = 1, .id = 8}, 0));
    fixture.peer().write(d::encode_frame(d::error_frame{.code = d::error_unknown_id, .channel = 2, .id = 9}, 0));

    THEN("the known ones are reported as drops, the unknown one ignored")
    {
      REQUIRE(wait_until([&fixture] -> bool { return fixture.events().dropped().size() == 2; }));
      CHECK(fixture.events().dropped().at(0).reason == arude::net::drop_reason::peer_expired);
      CHECK(fixture.events().dropped().at(1).reason == arude::net::drop_reason::peer_no_handler);
      CHECK(fixture.events().dropped().at(1).id == 9);
    }
  }

  WHEN("the peer pings")
  {
    fixture.peer().write_data({.id = 2}, numbered(1));
    fixture.peer().write(d::encode_frame(d::ping_frame{.nonce = 42, .time_us = 1}, 1));

    THEN("the answer echoes the nonce and acknowledges the frame")
    {
      const auto pong = fixture.peer().read_control(d::control_type::pong);
      REQUIRE(pong);
      const auto frame = d::parse_pong(pong->payload);
      REQUIRE(frame);
      CHECK(frame->nonce == 42);
      CHECK(frame->rx_frames == 1);
      CHECK(frame->time_us > 0);
    }
  }

  WHEN("the peer sends several frames")
  {
    for(auto seq = std::uint16_t{0}; seq < 3; ++seq)
    {
      fixture.peer().write_data({.id = 2, .seq = seq}, numbered(seq));
    }

    THEN("they are acknowledged within a few milliseconds")
    {
      auto acked = std::uint32_t{0};
      while(acked < 3)
      {
        const auto ack = fixture.peer().read_control(d::control_type::ack);
        REQUIRE(ack);
        acked = d::parse_ack(ack->payload)->rx_frames;
      }
      CHECK(acked == 3);
    }
  }
}

SCENARIO("a silent peer is detected by keepalive", "[net][com_prot][wire]")
{
  auto config = wire_fixture::quiet();
  config.keepalive = 10ms;
  config.resume = false;
  auto fixture = wire_fixture{config};
  fixture.connect();
  REQUIRE(fixture.peer().accept_client());

  WHEN("the peer answers nothing after the handshake")
  {
    THEN("the session pings, and then closes as link_lost")
    {
      CHECK(fixture.peer().read_control(d::control_type::ping));
      CHECK(fixture.closed_reason() == close_reason::link_lost);
    }
  }
}

SCENARIO("a handshake fails on what is not a proper answer", "[net][com_prot][wire]")
{
  WHEN("the host hangs up after reading the HELLO")
  {
    auto fixture = wire_fixture{};
    fixture.connect();
    REQUIRE(fixture.peer().read_control(d::control_type::hello));
    fixture.close_peer();

    THEN("the client gives up as handshake_failed")
    {
      CHECK(fixture.closed_reason() == close_reason::handshake_failed);
    }
  }

  WHEN("the host answers with some other control frame")
  {
    auto fixture = wire_fixture{};
    fixture.connect();
    REQUIRE(fixture.peer().read_control(d::control_type::hello));
    fixture.peer().write(d::encode_frame(d::ack_frame{}, 0));

    THEN("the client gives up as handshake_failed")
    {
      CHECK(fixture.closed_reason() == close_reason::handshake_failed);
    }
  }

  WHEN("a client's HELLO announces a frame limit below the minimum")
  {
    auto fixture = wire_fixture{};
    fixture.host();
    fixture.peer().write(d::encode_frame(d::hello_frame{.max_frame = 10}));

    THEN("the host gives up as handshake_failed")
    {
      CHECK(fixture.closed_reason() == close_reason::handshake_failed);
    }
  }
}

SCENARIO("every control frame too short for its type is a protocol error", "[net][com_prot][wire]")
{
  for(const auto type : {d::control_type::ping, d::control_type::pong, d::control_type::close, d::control_type::error})
  {
    auto fixture = wire_fixture{};
    fixture.connect();
    REQUIRE(fixture.peer().accept_client());
    REQUIRE(wait_until([&fixture] -> bool { return fixture.prot().state() == com_state::connected; }));
    INFO("control type " << static_cast<int>(type));
    fixture.peer().write(
      d::encode_header({.length = d::header_size, .control = true, .id = static_cast<std::uint16_t>(type)}));
    CHECK(fixture.closed_reason() == close_reason::protocol_error);
  }
}

SCENARIO("a session with the body CRC checks every message", "[net][com_prot][wire]")
{
  auto config = wire_fixture::quiet();
  config.body_crc = true;
  auto fixture = wire_fixture{config};
  fixture.connect();
  REQUIRE(fixture.peer().accept_client(d::capability_body_crc));
  REQUIRE(wait_until([&fixture] -> bool { return fixture.prot().state() == com_state::connected; }));
  const auto body = numbered(7);

  WHEN("a message carries the right CRC")
  {
    auto payload = body;
    const auto crc = u32_bytes(d::crc32c::of(body));
    payload.insert(payload.end(), crc.begin(), crc.end());
    fixture.peer().write_data({.id = 2}, payload);

    THEN("it is delivered without the trailer")
    {
      REQUIRE(wait_until([&fixture] -> bool { return fixture.events().message_count() == 1; }));
      CHECK(fixture.events().messages().front().body == body);
    }
  }

  WHEN("a message carries the wrong CRC")
  {
    auto payload = body;
    const auto crc = u32_bytes(d::crc32c::of(body) ^ 1U);
    payload.insert(payload.end(), crc.begin(), crc.end());
    fixture.peer().write_data({.id = 2}, payload);

    THEN("it is a protocol error")
    {
      CHECK(fixture.closed_reason() == close_reason::protocol_error);
      CHECK(fixture.events().message_count() == 0);
    }
  }

  WHEN("a last frame is too short to hold a CRC")
  {
    fixture.peer().write_data({.id = 2}, std::array{std::byte{1}, std::byte{2}});

    THEN("it is a protocol error")
    {
      CHECK(fixture.closed_reason() == close_reason::protocol_error);
    }
  }

  WHEN("the session sends a message")
  {
    fixture.prot().send(arude::net::message_id_t{5}, body);

    THEN("its last frame ends with the CRC of the body")
    {
      auto frame = fixture.peer().read_frame();
      while(frame && frame->header.control)
      {
        frame = fixture.peer().read_frame();
      }
      REQUIRE(frame);
      REQUIRE(frame->payload.size() == body.size() + d::crc_trailer_size);
      CHECK(d::decode_u32(std::span{frame->payload}.last<4>()) == d::crc32c::of(body));
    }
  }
}

SCENARIO("a higher channel overtakes at the next write, whose size is set", "[net][com_prot][wire]")
{
  auto config = wire_fixture::quiet();
  config.max_frame = 64;
  config.max_write_bytes = 64;
  // A link that holds two frames, so a write waits for the peer to read.
  auto fixture = wire_fixture{config, 128};
  fixture.connect();
  REQUIRE(fixture.peer().accept_client());
  REQUIRE(wait_until([&fixture] -> bool { return fixture.prot().state() == com_state::connected; }));

  WHEN("a small message on channel 0 follows a large one on channel 7 that is already being written")
  {
    fixture.prot().send(arude::net::message_id_t{3}, std::vector<std::byte>(20000), {.channel = 7});
    REQUIRE(fixture.peer().read_frame());
    fixture.prot().send(arude::net::message_id_t{2}, numbered(1), {.channel = 0});

    THEN("only the few frames already on their way come before it, not a write of 64 of them")
    {
      auto before = std::size_t{1};
      while(true)
      {
        const auto frame = fixture.peer().read_frame();
        REQUIRE(frame);
        if(frame->header.id == 2)
        {
          break;
        }
        ++before;
      }
      CHECK(before < 10);
    }
  }
}

SCENARIO("a flushing close does not wait for a message that was dropped", "[net][com_prot][wire]")
{
  auto config = wire_fixture::quiet();
  // One small frame fills the window, so the next message waits in its queue.
  config.max_frame = 64;
  config.window = 64;
  config.close_timeout = 5s;
  auto fixture = wire_fixture{config};
  fixture.connect();
  REQUIRE(fixture.peer().accept_client());
  REQUIRE(wait_until([&fixture] -> bool { return fixture.prot().state() == com_state::connected; }));

  WHEN("the last queued message expires while the close waits for an acknowledgement")
  {
    fixture.prot().send(arude::net::message_id_t{5}, numbered(1));
    fixture.prot().send(arude::net::message_id_t{5}, numbered(2), {.ttl = 20ms});
    fixture.prot().close(close_reason::normal, arude::net::close_mode::flush);
    const auto first = fixture.peer().read_frame();
    REQUIRE(first);
    REQUIRE_FALSE(first->header.control);
    std::this_thread::sleep_for(40ms);
    const auto acknowledged = std::chrono::steady_clock::now();
    fixture.peer().write(d::encode_frame(d::ack_frame{.rx_frames = 1}, 0));

    THEN("the CLOSE follows the acknowledgement, not the close timeout")
    {
      const auto close = fixture.peer().read_control(d::control_type::close);
      REQUIRE(close);
      CHECK(std::chrono::steady_clock::now() - acknowledged < 2s);
      fixture.close_peer();
      CHECK(fixture.closed_reason() == close_reason::normal);
      const auto dropped = fixture.events().dropped();
      REQUIRE(dropped.size() == 1);
      CHECK(dropped.front().reason == arude::net::drop_reason::expired);
    }
  }
}

SCENARIO("a flushing close gives up on a peer that never acknowledges", "[net][com_prot][wire]")
{
  auto fixture = wire_fixture{};
  fixture.connect();
  REQUIRE(fixture.peer().accept_client());
  REQUIRE(wait_until([&fixture] -> bool { return fixture.prot().state() == com_state::connected; }));

  WHEN("a message is sent and the session closed with flushing")
  {
    fixture.prot().send(arude::net::message_id_t{5}, numbered(1));
    fixture.prot().close();

    THEN("after the close timeout the CLOSE goes out anyway")
    {
      const auto close = fixture.peer().read_control(d::control_type::close);
      REQUIRE(close);
      CHECK(d::parse_close(close->payload)->reason == static_cast<std::uint8_t>(close_reason::normal));
      CHECK(fixture.closed_reason() == close_reason::normal);
    }
  }
}

// NOLINTEND(bugprone-unchecked-optional-access)
