///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "arude/net/detail/com_frame.hpp"
#include "arude/net/detail/crc.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// NOLINTBEGIN(bugprone-unchecked-optional-access): value() throws on an empty optional, which Catch reports as a
// failure.

namespace
{

namespace d = arude::net::detail;

///
/// The bytes of a string, as the CRC check values are defined over.
///
constexpr auto check_input = std::array{
  std::byte{'1'},
  std::byte{'2'},
  std::byte{'3'},
  std::byte{'4'},
  std::byte{'5'},
  std::byte{'6'},
  std::byte{'7'},
  std::byte{'8'},
  std::byte{'9'}};

///
/// The payload of an encoded frame, after decoding and checking its header.
///
auto payload_of(const std::vector<std::byte>& frame, const d::control_type expected) -> std::span<const std::byte>
{
  REQUIRE(frame.size() >= d::header_size);
  const auto header = d::decode_header(std::span{frame}.first<d::header_size>()).value();
  CHECK(header.control);
  CHECK(header.last);
  CHECK(header.id == static_cast<std::uint16_t>(expected));
  CHECK(header.length == frame.size());
  return std::span{frame}.subspan(d::header_size);
}

} // namespace

TEST_CASE("the checksums match their published check values", "[net][com_frame]")
{
  STATIC_REQUIRE(d::crc8_autosar(check_input) == 0xDF);
  STATIC_REQUIRE(d::crc32c::of(check_input) == 0xE3069283);

  SECTION("CRC-32C computed in pieces equals it computed at once")
  {
    auto crc = d::crc32c{};
    crc.update(std::span{check_input}.first(4));
    crc.update(std::span{check_input}.subspan(4));
    CHECK(crc.value() == 0xE3069283);
  }
}

TEST_CASE("a frame header survives encoding and decoding", "[net][com_frame]")
{
  const auto header = d::frame_header{
    .length = 32767,
    .control = false,
    .id = 1023,
    .last = false,
    .channel = 7,
    .compressed = true,
    .ttl = true,
    .seq = 0xBEEF};
  const auto bytes = d::encode_header(header);
  const auto decoded = d::decode_header(bytes).value();
  CHECK(decoded.length == 32767);
  CHECK_FALSE(decoded.control);
  CHECK(decoded.id == 1023);
  CHECK_FALSE(decoded.last);
  CHECK(decoded.channel == 7);
  CHECK(decoded.compressed);
  CHECK(decoded.ttl);
  CHECK(decoded.seq == 0xBEEF);

  SECTION("the layout is the one docs/com_prot.md gives")
  {
    const auto simple =
      d::encode_header(d::frame_header{.length = 9, .control = true, .id = 2, .last = true, .channel = 3});
    CHECK(simple[0] == std::byte{9});
    CHECK(simple[1] == std::byte{0x80});
    CHECK(simple[2] == std::byte{2});
    CHECK(simple[3] == std::byte{0x04U | (3U << 3U)});
  }

  SECTION("fields wider than their bits are masked")
  {
    const auto masked = d::decode_header(d::encode_header(d::frame_header{.id = 0xFFFF, .channel = 0xFF})).value();
    CHECK(masked.id == 1023);
    CHECK(masked.channel == 7);
  }

  SECTION("a flipped bit fails the CRC")
  {
    auto corrupt = bytes;
    corrupt[4] ^= std::byte{0x10};
    CHECK_FALSE(d::decode_header(corrupt));
  }

  SECTION("a length below the header size is refused")
  {
    CHECK_FALSE(d::decode_header(d::encode_header(d::frame_header{.length = 6})));
  }
}

TEST_CASE("every control frame survives encoding and parsing", "[net][com_frame]")
{
  auto token = d::session_token_t{};
  token.fill(std::byte{0x5A});

  SECTION("HELLO")
  {
    const auto frame = d::encode_frame(
      d::hello_frame{
        .version = 3,
        .capabilities = 0x80000003,
        .token = token,
        .rx_frames = 0xFFFFFFFE,
        .max_frame = 4096,
        .max_message = 1U << 24U,
        .keepalive_ms = 1000});
    const auto parsed = d::parse_hello(payload_of(frame, d::control_type::hello)).value();
    CHECK(parsed.version == 3);
    CHECK(parsed.capabilities == 0x80000003);
    CHECK(parsed.token == token);
    CHECK(parsed.rx_frames == 0xFFFFFFFE);
    CHECK(parsed.max_frame == 4096);
    CHECK(parsed.max_message == 1U << 24U);
    CHECK(parsed.keepalive_ms == 1000);
    CHECK(frame.size() == d::header_size + 39);
  }

  SECTION("HELLO_ACK")
  {
    const auto frame = d::encode_frame(
      d::hello_ack_frame{
        .capabilities = 1,
        .token = token,
        .rx_frames = 17,
        .resumed = true,
        .max_frame = 64,
        .max_message = 99,
        .keepalive_ms = 250,
        .grace_ms = 10000});
    const auto parsed = d::parse_hello_ack(payload_of(frame, d::control_type::hello_ack)).value();
    CHECK(parsed.version == d::protocol_version);
    CHECK(parsed.capabilities == 1);
    CHECK(parsed.token == token);
    CHECK(parsed.rx_frames == 17);
    CHECK(parsed.resumed);
    CHECK(parsed.max_frame == 64);
    CHECK(parsed.max_message == 99);
    CHECK(parsed.keepalive_ms == 250);
    CHECK(parsed.grace_ms == 10000);
    CHECK(frame.size() == d::header_size + 44);
  }

  SECTION("ACK, carrying the sender's count in seq")
  {
    const auto frame = d::encode_frame(d::ack_frame{.rx_frames = 0x12345678}, 0x0001ABCD);
    const auto parsed = d::parse_ack(payload_of(frame, d::control_type::ack)).value();
    CHECK(parsed.rx_frames == 0x12345678);
    CHECK(d::decode_header(std::span{frame}.first<d::header_size>()).value().seq == 0xABCD);
    CHECK(frame.size() == 11);
  }

  SECTION("PING and PONG")
  {
    const auto ping = d::encode_frame(d::ping_frame{.nonce = 7, .time_us = 0x0102030405060708}, 0);
    const auto parsed_ping = d::parse_ping(payload_of(ping, d::control_type::ping)).value();
    CHECK(parsed_ping.nonce == 7);
    CHECK(parsed_ping.time_us == 0x0102030405060708);
    CHECK(ping.size() == 19);

    const auto pong = d::encode_frame(d::pong_frame{.nonce = 7, .time_us = 42, .rx_frames = 9}, 0);
    const auto parsed_pong = d::parse_pong(payload_of(pong, d::control_type::pong)).value();
    CHECK(parsed_pong.nonce == 7);
    CHECK(parsed_pong.time_us == 42);
    CHECK(parsed_pong.rx_frames == 9);
    CHECK(pong.size() == 23);
  }

  SECTION("CLOSE and ERROR, with their text")
  {
    const auto close = d::encode_frame(d::close_frame{.reason = 2, .text = "bad seq"}, 0);
    const auto parsed_close = d::parse_close(payload_of(close, d::control_type::close)).value();
    CHECK(parsed_close.reason == 2);
    CHECK(parsed_close.text == "bad seq");

    const auto error = d::encode_frame(d::error_frame{.code = 2, .channel = 5, .id = 300, .text = "late"}, 0);
    const auto parsed_error = d::parse_error(payload_of(error, d::control_type::error)).value();
    CHECK(parsed_error.code == 2);
    CHECK(parsed_error.channel == 5);
    CHECK(parsed_error.id == 300);
    CHECK(parsed_error.text == "late");
  }
}

TEST_CASE("a short or foreign payload is refused", "[net][com_frame]")
{
  const auto hello = d::encode_frame(d::hello_frame{});
  const auto payload = std::span{hello}.subspan(d::header_size);

  CHECK_FALSE(d::parse_hello(payload.first(payload.size() - 1)));
  CHECK_FALSE(d::parse_hello_ack(payload));
  CHECK_FALSE(d::parse_ack(payload.first(3)));
  CHECK_FALSE(d::parse_ping(payload.first(11)));
  CHECK_FALSE(d::parse_pong(payload.first(15)));
  CHECK_FALSE(d::parse_close({}));
  CHECK_FALSE(d::parse_error(payload.first(4)));

  SECTION("a HELLO without the magic")
  {
    auto foreign = std::vector<std::byte>(payload.begin(), payload.end());
    foreign[0] = std::byte{'x'};
    CHECK_FALSE(d::parse_hello(foreign));
    CHECK_FALSE(d::parse_hello_ack(foreign));
  }

  SECTION("longer payloads are fine: the extra bytes are a later version's")
  {
    auto longer = std::vector<std::byte>(payload.begin(), payload.end());
    longer.resize(longer.size() + 8);
    CHECK(d::parse_hello(longer));
  }
}

TEST_CASE("text is clipped on a UTF-8 boundary", "[net][com_frame]")
{
  const auto short_text = std::string{"fine"};
  CHECK(d::clip_text(short_text) == short_text);

  const auto ascii = std::string(300, 'a');
  CHECK(d::clip_text(ascii).size() == d::max_text_size);

  // 199 ASCII bytes and then "é", two bytes that straddle the limit.
  const auto straddling = std::string(199, 'a') + "\xC3\xA9" + "tail";
  CHECK(d::clip_text(straddling).size() == 199);

  const auto close = d::encode_frame(d::close_frame{.text = ascii}, 0);
  CHECK(close.size() == d::header_size + 1 + d::max_text_size);
}

TEST_CASE("serial arithmetic orders counters across the wrap", "[net][com_frame]")
{
  STATIC_REQUIRE(d::serial_after(1, 0));
  STATIC_REQUIRE(d::serial_after(0, 0xFFFFFFFF));
  STATIC_REQUIRE_FALSE(d::serial_after(0xFFFFFFFF, 0));
  STATIC_REQUIRE_FALSE(d::serial_after(5, 5));
  STATIC_REQUIRE_FALSE(d::serial_after(0x80000000, 0));

  CHECK(d::decode_u32(d::encode_u32(0xDEADBEEF)) == 0xDEADBEEF);
}

// NOLINTEND(bugprone-unchecked-optional-access)
