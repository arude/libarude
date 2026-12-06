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

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace arude::net::detail
{

namespace
{

///
/// Appends little-endian fields to a frame under construction.
///
class frame_writer final
{
public: // Structors
  ///
  /// Starts a control frame, leaving room for its header.
  /// \param type The control type.
  /// \param seq The sender's DATA frame count.
  ///
  frame_writer(control_type type, std::uint32_t seq);

public: // Methods
  ///
  /// Appends one byte.
  ///
  auto u8(std::uint8_t value) -> frame_writer&;

  ///
  /// Appends a u16.
  ///
  auto u16(std::uint16_t value) -> frame_writer&;

  ///
  /// Appends a u32.
  ///
  auto u32(std::uint32_t value) -> frame_writer&;

  ///
  /// Appends a u64.
  ///
  auto u64(std::uint64_t value) -> frame_writer&;

  ///
  /// Appends raw bytes.
  ///
  auto bytes(std::span<const std::byte> value) -> frame_writer&;

  ///
  /// Appends text, clipped to max_text_size.
  ///
  auto text(std::string_view value) -> frame_writer&;

  ///
  /// Writes the header in front and hands the frame over.
  /// \return The finished frame.
  ///
  [[nodiscard]] auto finish() -> std::vector<std::byte>;

private: // Variables
  frame_header header_;
  std::vector<std::byte> frame_;
};

///
///
frame_writer::frame_writer(const control_type type, const std::uint32_t seq)
  : header_{.control = true, .id = static_cast<std::uint16_t>(type), .seq = static_cast<std::uint16_t>(seq)}
  , frame_(header_size)
{
}

///
///
auto frame_writer::u8(const std::uint8_t value) -> frame_writer&
{
  frame_.push_back(std::byte{value});
  return *this;
}

///
///
auto frame_writer::u16(const std::uint16_t value) -> frame_writer&
{
  return u8(static_cast<std::uint8_t>(value)).u8(static_cast<std::uint8_t>(value >> 8U));
}

///
///
auto frame_writer::u32(const std::uint32_t value) -> frame_writer&
{
  return bytes(encode_u32(value));
}

///
///
auto frame_writer::u64(const std::uint64_t value) -> frame_writer&
{
  return u32(static_cast<std::uint32_t>(value)).u32(static_cast<std::uint32_t>(value >> 32U));
}

///
///
auto frame_writer::bytes(const std::span<const std::byte> value) -> frame_writer&
{
  frame_.insert(frame_.end(), value.begin(), value.end());
  return *this;
}

///
///
auto frame_writer::text(const std::string_view value) -> frame_writer&
{
  const auto clipped = clip_text(value);
  return bytes(std::as_bytes(std::span{clipped}));
}

///
///
auto frame_writer::finish() -> std::vector<std::byte>
{
  header_.length = static_cast<std::uint16_t>(frame_.size());
  const auto encoded = encode_header(header_);
  std::ranges::copy(encoded, frame_.begin());
  return std::move(frame_);
}

///
/// Reads little-endian fields from a payload, remembering whether it ran short.
///
class payload_reader final
{
public: // Structors
  ///
  /// Starts at the beginning of a payload.
  /// \param payload The bytes after the header.
  ///
  explicit payload_reader(std::span<const std::byte> payload);

public: // Methods
  ///
  /// Reads one byte, or 0 past the end.
  ///
  auto u8() -> std::uint8_t;

  ///
  /// Reads a u16, or 0 past the end.
  ///
  auto u16() -> std::uint16_t;

  ///
  /// Reads a u32, or 0 past the end.
  ///
  auto u32() -> std::uint32_t;

  ///
  /// Reads a u64, or 0 past the end.
  ///
  auto u64() -> std::uint64_t;

  ///
  /// Reads a fixed number of bytes into an array, or leaves it alone past the end.
  ///
  template<std::size_t N>
  auto bytes(std::array<std::byte, N>& target) -> void;

  ///
  /// Reads whatever is left, as text.
  ///
  auto rest_as_text() -> std::string;

  ///
  /// Says whether every read so far was within the payload.
  ///
  [[nodiscard]] auto ok() const -> bool;

private: // Methods
  ///
  /// Takes the next bytes, or marks the reader short.
  ///
  auto take(std::size_t count) -> std::span<const std::byte>;

private: // Variables
  std::span<const std::byte> rest_;
  bool ok_ = true;
};

///
///
payload_reader::payload_reader(const std::span<const std::byte> payload)
  : rest_{payload}
{
}

///
///
auto payload_reader::u8() -> std::uint8_t
{
  const auto taken = take(1);
  return taken.empty() ? std::uint8_t{0} : static_cast<std::uint8_t>(taken.front());
}

///
///
auto payload_reader::u16() -> std::uint16_t
{
  const auto taken = take(2);
  if(taken.empty())
  {
    return 0;
  }
  return static_cast<std::uint16_t>(
    static_cast<std::uint16_t>(taken[0]) | static_cast<std::uint16_t>(static_cast<std::uint16_t>(taken[1]) << 8U));
}

///
///
auto payload_reader::u32() -> std::uint32_t
{
  const auto taken = take(4);
  return taken.empty() ? std::uint32_t{0} : decode_u32(taken.first<4>());
}

///
///
auto payload_reader::u64() -> std::uint64_t
{
  const auto low = std::uint64_t{u32()};
  const auto high = std::uint64_t{u32()};
  return low | (high << 32U);
}

///
///
template<std::size_t N>
auto payload_reader::bytes(std::array<std::byte, N>& target) -> void
{
  const auto taken = take(N);
  if(!taken.empty())
  {
    std::ranges::copy(taken, target.begin());
  }
}

///
///
auto payload_reader::rest_as_text() -> std::string
{
  auto text = std::string(rest_.size(), '\0');
  std::ranges::transform(rest_, text.begin(), [](const std::byte b) -> char { return static_cast<char>(b); });
  rest_ = {};
  return text;
}

///
///
auto payload_reader::ok() const -> bool
{
  return ok_;
}

///
///
auto payload_reader::take(const std::size_t count) -> std::span<const std::byte>
{
  if(!ok_ || rest_.size() < count)
  {
    ok_ = false;
    return {};
  }
  const auto taken = rest_.first(count);
  rest_ = rest_.subspan(count);
  return taken;
}

///
/// Reads and checks the magic at the start of a HELLO or HELLO_ACK.
///
auto read_magic(payload_reader& reader) -> bool
{
  auto magic = std::array<std::byte, protocol_magic.size()>{};
  reader.bytes(magic);
  return reader.ok() && magic == protocol_magic;
}

} // namespace

///
///
auto encode_header(const frame_header& header) -> header_bytes_t
{
  // The fields widen to unsigned first, since a std::uint16_t or
  // std::uint8_t would be promoted to int for each operator.
  static constexpr auto length_mask = 0x7FFFU;
  static constexpr auto id_mask = 0x03FFU;
  static constexpr auto channel_mask = 0x07U;
  const auto word0 =
    static_cast<std::uint16_t>((unsigned{header.length} & length_mask) | (header.control ? 0x8000U : 0U));
  const auto word1 = static_cast<std::uint16_t>(
    (unsigned{header.id} & id_mask) |
    (header.last ? 0x0400U : 0U) |
    ((unsigned{header.channel} & channel_mask) << 11U) |
    (header.compressed ? 0x4000U : 0U) |
    (header.ttl ? 0x8000U : 0U));
  auto bytes = header_bytes_t{
    std::byte{static_cast<std::uint8_t>(word0)},
    std::byte{static_cast<std::uint8_t>(word0 >> 8U)},
    std::byte{static_cast<std::uint8_t>(word1)},
    std::byte{static_cast<std::uint8_t>(word1 >> 8U)},
    std::byte{static_cast<std::uint8_t>(header.seq)},
    std::byte{static_cast<std::uint8_t>(header.seq >> 8U)},
    std::byte{0}};
  bytes.back() = std::byte{crc8_autosar(std::span{bytes}.first<header_size - 1>())};
  return bytes;
}

///
///
auto decode_header(const std::span<const std::byte, header_size> bytes) -> std::optional<frame_header>
{
  if(crc8_autosar(bytes.first<header_size - 1>()) != static_cast<std::uint8_t>(bytes.back()))
  {
    return std::nullopt;
  }
  const auto word = [&bytes](const std::size_t index) -> std::uint16_t
  {
    return static_cast<std::uint16_t>(
      static_cast<std::uint16_t>(bytes[index]) |
      static_cast<std::uint16_t>(static_cast<std::uint16_t>(bytes[index + 1]) << 8U));
  };
  const auto word0 = word(0);
  const auto word1 = word(2);
  auto header = frame_header{
    .length = static_cast<std::uint16_t>(word0 & 0x7FFFU),
    .control = (word0 & 0x8000U) != 0,
    .id = static_cast<std::uint16_t>(word1 & 0x03FFU),
    .last = (word1 & 0x0400U) != 0,
    .channel = static_cast<std::uint8_t>((unsigned{word1} >> 11U) & 0x07U),
    .compressed = (word1 & 0x4000U) != 0,
    .ttl = (word1 & 0x8000U) != 0,
    .seq = word(4)};
  if(header.length < header_size)
  {
    return std::nullopt;
  }
  return header;
}

///
///
auto encode_frame(const hello_frame& frame) -> std::vector<std::byte>
{
  return frame_writer{control_type::hello, 0}
    .bytes(protocol_magic)
    .u8(frame.version)
    .u32(frame.capabilities)
    .bytes(frame.token)
    .u32(frame.rx_frames)
    .u16(frame.max_frame)
    .u32(frame.max_message)
    .u32(frame.keepalive_ms)
    .finish();
}

///
///
auto encode_frame(const hello_ack_frame& frame) -> std::vector<std::byte>
{
  return frame_writer{control_type::hello_ack, 0}
    .bytes(protocol_magic)
    .u8(frame.version)
    .u32(frame.capabilities)
    .bytes(frame.token)
    .u32(frame.rx_frames)
    .u8(frame.resumed ? 1 : 0)
    .u16(frame.max_frame)
    .u32(frame.max_message)
    .u32(frame.keepalive_ms)
    .u32(frame.grace_ms)
    .finish();
}

///
///
auto encode_frame(const ack_frame& frame, const std::uint32_t seq) -> std::vector<std::byte>
{
  return frame_writer{control_type::ack, seq}.u32(frame.rx_frames).finish();
}

///
///
auto encode_frame(const ping_frame& frame, const std::uint32_t seq) -> std::vector<std::byte>
{
  return frame_writer{control_type::ping, seq}.u32(frame.nonce).u64(frame.time_us).finish();
}

///
///
auto encode_frame(const pong_frame& frame, const std::uint32_t seq) -> std::vector<std::byte>
{
  return frame_writer{control_type::pong, seq}.u32(frame.nonce).u64(frame.time_us).u32(frame.rx_frames).finish();
}

///
///
auto encode_frame(const close_frame& frame, const std::uint32_t seq) -> std::vector<std::byte>
{
  return frame_writer{control_type::close, seq}.u8(frame.reason).text(frame.text).finish();
}

///
///
auto encode_frame(const error_frame& frame, const std::uint32_t seq) -> std::vector<std::byte>
{
  return frame_writer{control_type::error, seq}
    .u16(frame.code)
    .u8(frame.channel)
    .u16(frame.id)
    .text(frame.text)
    .finish();
}

///
///
auto parse_hello(const std::span<const std::byte> payload) -> std::optional<hello_frame>
{
  auto reader = payload_reader{payload};
  if(!read_magic(reader))
  {
    return std::nullopt;
  }
  auto frame = hello_frame{};
  frame.version = reader.u8();
  frame.capabilities = reader.u32();
  reader.bytes(frame.token);
  frame.rx_frames = reader.u32();
  frame.max_frame = reader.u16();
  frame.max_message = reader.u32();
  frame.keepalive_ms = reader.u32();
  return reader.ok() ? std::optional{frame} : std::nullopt;
}

///
///
auto parse_hello_ack(const std::span<const std::byte> payload) -> std::optional<hello_ack_frame>
{
  auto reader = payload_reader{payload};
  if(!read_magic(reader))
  {
    return std::nullopt;
  }
  auto frame = hello_ack_frame{};
  frame.version = reader.u8();
  frame.capabilities = reader.u32();
  reader.bytes(frame.token);
  frame.rx_frames = reader.u32();
  frame.resumed = reader.u8() != 0;
  frame.max_frame = reader.u16();
  frame.max_message = reader.u32();
  frame.keepalive_ms = reader.u32();
  frame.grace_ms = reader.u32();
  return reader.ok() ? std::optional{frame} : std::nullopt;
}

///
///
auto parse_ack(const std::span<const std::byte> payload) -> std::optional<ack_frame>
{
  auto reader = payload_reader{payload};
  const auto frame = ack_frame{.rx_frames = reader.u32()};
  return reader.ok() ? std::optional{frame} : std::nullopt;
}

///
///
auto parse_ping(const std::span<const std::byte> payload) -> std::optional<ping_frame>
{
  auto reader = payload_reader{payload};
  auto frame = ping_frame{};
  frame.nonce = reader.u32();
  frame.time_us = reader.u64();
  return reader.ok() ? std::optional{frame} : std::nullopt;
}

///
///
auto parse_pong(const std::span<const std::byte> payload) -> std::optional<pong_frame>
{
  auto reader = payload_reader{payload};
  auto frame = pong_frame{};
  frame.nonce = reader.u32();
  frame.time_us = reader.u64();
  frame.rx_frames = reader.u32();
  return reader.ok() ? std::optional{frame} : std::nullopt;
}

///
///
auto parse_close(const std::span<const std::byte> payload) -> std::optional<close_frame>
{
  auto reader = payload_reader{payload};
  auto frame = close_frame{};
  frame.reason = reader.u8();
  if(!reader.ok())
  {
    return std::nullopt;
  }
  frame.text = reader.rest_as_text();
  return frame;
}

///
///
auto parse_error(const std::span<const std::byte> payload) -> std::optional<error_frame>
{
  auto reader = payload_reader{payload};
  auto frame = error_frame{};
  frame.code = reader.u16();
  frame.channel = reader.u8();
  frame.id = reader.u16();
  if(!reader.ok())
  {
    return std::nullopt;
  }
  frame.text = reader.rest_as_text();
  return frame;
}

///
///
auto encode_u32(const std::uint32_t value) -> std::array<std::byte, 4>
{
  return {
    std::byte{static_cast<std::uint8_t>(value)},
    std::byte{static_cast<std::uint8_t>(value >> 8U)},
    std::byte{static_cast<std::uint8_t>(value >> 16U)},
    std::byte{static_cast<std::uint8_t>(value >> 24U)}};
}

///
///
auto decode_u32(const std::span<const std::byte, 4> bytes) -> std::uint32_t
{
  return static_cast<std::uint32_t>(bytes[0]) |
         (static_cast<std::uint32_t>(bytes[1]) << 8U) |
         (static_cast<std::uint32_t>(bytes[2]) << 16U) |
         (static_cast<std::uint32_t>(bytes[3]) << 24U);
}

///
///
auto clip_text(const std::string_view text) -> std::string_view
{
  if(text.size() <= max_text_size)
  {
    return text;
  }
  // Back off over UTF-8 continuation bytes, 10xxxxxx, so no character is cut in half.
  auto end = max_text_size;
  while(end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0U) == 0x80U)
  {
    --end;
  }
  return text.substr(0, end);
}

} // namespace arude::net::detail
