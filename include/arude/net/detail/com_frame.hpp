///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The com_prot wire format, as docs/com_prot.md specifies it: constants, the
/// frame header with its encoder and decoder, and the payload of every control
/// frame with its encoder and parser. Nothing here keeps state.
///
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace arude::net::detail
{

///
/// Bytes in a frame header.
///
inline constexpr auto header_size = std::size_t{7};

///
/// Largest frame the format can describe: 15 bits of length.
///
inline constexpr auto max_frame_size = std::size_t{32767};

///
/// Smallest frame size limit a peer may announce.
///
inline constexpr auto min_frame_size_limit = std::size_t{64};

///
/// Bytes of the deadline field in front of a first frame's payload.
///
inline constexpr auto ttl_field_size = std::size_t{4};

///
/// Bytes of the body CRC trailer on a last frame.
///
inline constexpr auto crc_trailer_size = std::size_t{4};

///
/// Most bytes of free text a CLOSE or ERROR frame carries.
///
inline constexpr auto max_text_size = std::size_t{200};

///
/// The protocol version this implementation speaks.
///
inline constexpr auto protocol_version = std::uint8_t{1};

///
/// The four bytes a HELLO and a HELLO_ACK start with.
///
inline constexpr auto protocol_magic = std::array{std::byte{'a'}, std::byte{'r'}, std::byte{'c'}, std::byte{'p'}};

///
/// Capability bit: the session survives a lost link.
///
inline constexpr auto capability_resume = std::uint32_t{1} << 0U;

///
/// Capability bit: last frames carry a CRC-32C of the message body.
///
inline constexpr auto capability_body_crc = std::uint32_t{1} << 1U;

///
/// The type of a control frame, in its id field.
///
enum class control_type : std::uint8_t
{
  hello = 0,
  hello_ack = 1,
  ack = 2,
  ping = 3,
  pong = 4,
  close = 5,
  error = 6
};

///
/// A session token: all zero asks for a new session.
///
using session_token_t = std::array<std::byte, 16>;

///
/// The fields of a frame header, decoded.
///
struct frame_header final
{
  std::uint16_t length = header_size; ///< Whole frame, header included.
  bool control = false;               ///< C: a control frame rather than DATA.
  std::uint16_t id = 0;               ///< Message id, or control type.
  bool last = true;                   ///< LAST: the message's last frame.
  std::uint8_t channel = 0;           ///< Channel, 0 to 7.
  bool compressed = false;            ///< Z: reserved, never set in version 1.
  bool ttl = false;                   ///< TTL: a deadline precedes the payload.
  std::uint16_t seq = 0;              ///< Low 16 bits of the sender's DATA frame count.
};

///
/// A frame header, encoded.
///
using header_bytes_t = std::array<std::byte, header_size>;

///
/// Encodes a header, CRC included.
/// \param header The fields; id and channel are masked to their widths.
/// \return The 7 bytes.
///
[[nodiscard]] auto encode_header(const frame_header& header) -> header_bytes_t;

///
/// Decodes a header and checks its CRC and length.
/// \param bytes The 7 bytes.
/// \return The fields, or nothing if the CRC fails or the length is below 7.
///
[[nodiscard]] auto decode_header(std::span<const std::byte, header_size> bytes) -> std::optional<frame_header>;

///
/// HELLO: a client opens or resumes a session.
///
struct hello_frame final
{
  std::uint8_t version = protocol_version; ///< Highest protocol version the client speaks.
  std::uint32_t capabilities = 0;          ///< Capabilities the client offers, one bit each.
  session_token_t token{};                 ///< All zero for a new session, or the token of the session to resume.
  std::uint32_t rx_frames = 0;             ///< DATA frames the client has received in the session to resume.
  std::uint16_t max_frame = 0;             ///< Largest frame the client accepts, 64 to 32767 bytes.
  std::uint32_t max_message = 0;           ///< Largest message body the client accepts, in bytes.
  std::uint32_t keepalive_ms = 0;          ///< Keepalive interval the client would like; 0 for none.
};

///
/// HELLO_ACK: the host's answer.
///
struct hello_ack_frame final
{
  std::uint8_t version = protocol_version; ///< Version both sides speak.
  std::uint32_t capabilities = 0;          ///< Capabilities both sides offer, one bit each.
  session_token_t token{};                 ///< The session's token; nonzero only with resume.
  std::uint32_t rx_frames = 0;             ///< DATA frames the host has received in the session.
  bool resumed = false;                    ///< True if an existing session was resumed.
  std::uint16_t max_frame = 0;             ///< Largest frame the host accepts, 64 to 32767 bytes.
  std::uint32_t max_message = 0;           ///< Largest message body the host accepts, in bytes.
  std::uint32_t keepalive_ms = 0;          ///< Keepalive interval the host would like; 0 for none.
  std::uint32_t grace_ms = 0;              ///< How long the host keeps a suspended session.
};

///
/// ACK: every DATA frame below rx_frames has arrived.
///
struct ack_frame final
{
  std::uint32_t rx_frames = 0; ///< DATA frames received so far, all of them in order.
};

///
/// PING: a keepalive probe.
///
struct ping_frame final
{
  std::uint32_t nonce = 0;   ///< Echoed by the PONG.
  std::uint64_t time_us = 0; ///< Sender's system clock, microseconds since the epoch.
};

///
/// PONG: the answer to a PING, which also acknowledges.
///
struct pong_frame final
{
  std::uint32_t nonce = 0;     ///< The PING's nonce.
  std::uint64_t time_us = 0;   ///< Responder's system clock when it answered.
  std::uint32_t rx_frames = 0; ///< DATA frames received so far, as an ACK carries.
};

///
/// CLOSE: the session ends on purpose.
///
struct close_frame final
{
  std::uint8_t reason = 0; ///< A close_reason, as on the wire.
  std::string text;        ///< Free text for logs.
};

///
/// ERROR: one message could not be delivered.
///
struct error_frame final
{
  std::uint16_t code = 0;   ///< What went wrong, as on the wire: 1 unknown id, 2 expired.
  std::uint8_t channel = 0; ///< Channel of the message.
  std::uint16_t id = 0;     ///< Id of the message.
  std::string text;         ///< Free text for logs.
};

///
/// ERROR code: no handler takes the message's id.
///
inline constexpr auto error_unknown_id = std::uint16_t{1};

///
/// ERROR code: the message arrived past its deadline.
///
inline constexpr auto error_expired = std::uint16_t{2};

///
/// Encodes a whole HELLO frame.
/// \param frame The payload.
/// \return Header and payload.
///
[[nodiscard]] auto encode_frame(const hello_frame& frame) -> std::vector<std::byte>;

///
/// Encodes a whole HELLO_ACK frame.
/// \param frame The payload.
/// \return Header and payload.
///
[[nodiscard]] auto encode_frame(const hello_ack_frame& frame) -> std::vector<std::byte>;

///
/// Encodes a whole ACK frame.
/// \param frame The payload.
/// \param seq The sender's DATA frame count.
/// \return Header and payload.
///
[[nodiscard]] auto encode_frame(const ack_frame& frame, std::uint32_t seq) -> std::vector<std::byte>;

///
/// Encodes a whole PING frame.
/// \param frame The payload.
/// \param seq The sender's DATA frame count.
/// \return Header and payload.
///
[[nodiscard]] auto encode_frame(const ping_frame& frame, std::uint32_t seq) -> std::vector<std::byte>;

///
/// Encodes a whole PONG frame.
/// \param frame The payload.
/// \param seq The sender's DATA frame count.
/// \return Header and payload.
///
[[nodiscard]] auto encode_frame(const pong_frame& frame, std::uint32_t seq) -> std::vector<std::byte>;

///
/// Encodes a whole CLOSE frame; text beyond max_text_size is cut.
/// \param frame The payload.
/// \param seq The sender's DATA frame count.
/// \return Header and payload.
///
[[nodiscard]] auto encode_frame(const close_frame& frame, std::uint32_t seq) -> std::vector<std::byte>;

///
/// Encodes a whole ERROR frame; text beyond max_text_size is cut.
/// \param frame The payload.
/// \param seq The sender's DATA frame count.
/// \return Header and payload.
///
[[nodiscard]] auto encode_frame(const error_frame& frame, std::uint32_t seq) -> std::vector<std::byte>;

///
/// Parses a HELLO payload.
/// \param payload The bytes after the header.
/// \return The fields, or nothing if too short or the magic is wrong.
///
[[nodiscard]] auto parse_hello(std::span<const std::byte> payload) -> std::optional<hello_frame>;

///
/// Parses a HELLO_ACK payload.
/// \param payload The bytes after the header.
/// \return The fields, or nothing if too short or the magic is wrong.
///
[[nodiscard]] auto parse_hello_ack(std::span<const std::byte> payload) -> std::optional<hello_ack_frame>;

///
/// Parses an ACK payload.
/// \param payload The bytes after the header.
/// \return The fields, or nothing if too short.
///
[[nodiscard]] auto parse_ack(std::span<const std::byte> payload) -> std::optional<ack_frame>;

///
/// Parses a PING payload.
/// \param payload The bytes after the header.
/// \return The fields, or nothing if too short.
///
[[nodiscard]] auto parse_ping(std::span<const std::byte> payload) -> std::optional<ping_frame>;

///
/// Parses a PONG payload.
/// \param payload The bytes after the header.
/// \return The fields, or nothing if too short.
///
[[nodiscard]] auto parse_pong(std::span<const std::byte> payload) -> std::optional<pong_frame>;

///
/// Parses a CLOSE payload.
/// \param payload The bytes after the header.
/// \return The fields, or nothing if too short.
///
[[nodiscard]] auto parse_close(std::span<const std::byte> payload) -> std::optional<close_frame>;

///
/// Parses an ERROR payload.
/// \param payload The bytes after the header.
/// \return The fields, or nothing if too short.
///
[[nodiscard]] auto parse_error(std::span<const std::byte> payload) -> std::optional<error_frame>;

///
/// Writes a u32 in little endian.
/// \param value The value.
/// \return The 4 bytes.
///
[[nodiscard]] auto encode_u32(std::uint32_t value) -> std::array<std::byte, 4>;

///
/// Reads a u32 in little endian.
/// \param bytes At least 4 bytes; the first 4 are read.
/// \return The value.
///
[[nodiscard]] auto decode_u32(std::span<const std::byte, 4> bytes) -> std::uint32_t;

///
/// Says whether a is after b in serial-number arithmetic (RFC 1982) over 32 bits.
/// \param a A counter.
/// \param b Another counter.
/// \return True if a is ahead of b by less than half the range.
///
[[nodiscard]] constexpr auto serial_after(const std::uint32_t a, const std::uint32_t b) -> bool
{
  return a != b && static_cast<std::uint32_t>(a - b) < (std::uint32_t{1} << 31U);
}

///
/// Cuts text to what a CLOSE or ERROR frame carries, on a UTF-8 boundary.
/// \param text The text.
/// \return At most max_text_size bytes of it.
///
[[nodiscard]] auto clip_text(std::string_view text) -> std::string_view;

} // namespace arude::net::detail
