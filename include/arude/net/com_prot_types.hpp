///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The vocabulary of arude::net::com_prot: message ids and channels with the
/// concepts that accept them, the session states and roles, the reasons a
/// session closes or a message is dropped. arude/enum.hpp makes the enums
/// formattable by name.
///
#pragma once

#include "arude/enum.hpp" // IWYU pragma: keep: the formatter for every enum below.

#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>

namespace arude::net
{

///
/// Identifies what a message is, and so which handler receives it: 0 to max_message_id.
///
using message_id_t = std::uint16_t;

///
/// A send priority: 0, the highest, to channel_count - 1.
///
using channel_t = std::uint8_t;

///
/// Largest message id; ids have 10 bits on the wire.
///
inline constexpr auto max_message_id = message_id_t{1023};

///
/// Number of channels; channels have 3 bits on the wire.
///
inline constexpr auto channel_count = std::size_t{8};

///
/// A message id, or an enum whose underlying type is message_id_t, so that an
/// application can name its messages.
///
template<typename T>
concept message_id_c =
  std::same_as<T, message_id_t> || (std::is_enum_v<T> && std::same_as<std::underlying_type_t<T>, message_id_t>);

///
/// A channel, or an enum whose underlying type is channel_t, so that an
/// application can name its channels.
///
template<typename T>
concept channel_c =
  std::same_as<T, channel_t> || (std::is_enum_v<T> && std::same_as<std::underlying_type_t<T>, channel_t>);

///
/// Converts a message id or an enum naming one to message_id_t.
/// \param id The id.
/// \return The id as a number.
///
[[nodiscard]] constexpr auto to_message_id(const message_id_c auto id) -> message_id_t
{
  return static_cast<message_id_t>(id);
}

///
/// Converts a channel or an enum naming one to channel_t.
/// \param channel The channel.
/// \return The channel as a number.
///
[[nodiscard]] constexpr auto to_channel(const channel_c auto channel) -> channel_t
{
  return static_cast<channel_t>(channel);
}

///
/// Where a session is.
///
enum class com_state : std::uint8_t
{
  idle,        ///< Never started.
  handshaking, ///< Exchanging HELLO and HELLO_ACK over a transport.
  connected,   ///< Established; messages flow.
  suspended,   ///< The link was lost and the session waits to be resumed.
  closing,     ///< CLOSE was sent or received; the transport is being shut down.
  closed       ///< Over. A client or host may start a new session from here.
};

///
/// Which side of a session this is.
///
enum class com_role : std::uint8_t
{
  none,   ///< No session yet.
  client, ///< Opens sessions, and reconnects to resume one.
  host    ///< Accepts sessions.
};

///
/// Why a session ended.
/// Values below 64 travel in CLOSE frames; the others are only ever local.
/// Both stay inside magic_enum's default range, so all of them format by name.
///
enum class close_reason : std::uint8_t
{
  normal = 0,              ///< The application closed the session.
  going_away = 1,          ///< The process is shutting down.
  protocol_error = 2,      ///< A malformed or unexpected frame, or a failed CRC.
  version_unsupported = 3, ///< No protocol version in common.
  message_too_large = 4,   ///< A message exceeded the receiver's limit.
  queue_overflow = 5,      ///< A channel's send queue overflowed.
  link_lost = 64,          ///< The transport failed or went silent, and the session could not be resumed.
  session_expired = 65,    ///< The link was lost and not restored within the grace period.
  handshake_failed = 66,   ///< The handshake did not complete in time, or was malformed.
  unknown = 67             ///< The peer gave a reason this version has no name for; its number is in the text.
};

///
/// How a session ended: the reason, and which side gave it.
///
struct close_info final
{
  close_reason reason = close_reason::normal; ///< Why it ended.
  bool by_peer = false;                       ///< True if the peer sent the CLOSE.
  std::string text;                           ///< Free text for logs, from the CLOSE frame or the local cause.
};

///
/// Whether closing a session first delivers what is queued.
///
enum class close_mode : std::uint8_t
{
  flush,    ///< Wait, up to the close timeout, for everything queued to be acknowledged.
  immediate ///< Send CLOSE at once; what is queued is discarded.
};

///
/// Why a message was not delivered.
///
enum class drop_reason : std::uint8_t
{
  expired,            ///< Its deadline passed before it could be sent.
  too_large,          ///< It exceeds what the peer accepts.
  not_connected,      ///< It was sent with the session closed, or was still queued when it closed.
  session_reset,      ///< It was queued for a session the peer no longer knew.
  no_handler,         ///< It arrived here, and no handler takes its id.
  peer_no_handler,    ///< The peer reported that no handler takes its id.
  peer_expired,       ///< The peer received it past its deadline.
  expired_on_arrival, ///< It arrived here past its deadline.
  queue_overflow      ///< Its channel's send queue was full, which also closes the session.
};

///
/// A message that was not delivered, and why.
/// A message a session had begun to send when it ended is not reported: the
/// peer may hold it.
///
struct dropped_message final
{
  channel_t channel = 0;                     ///< Channel it was sent on.
  message_id_t id = 0;                       ///< Its message id.
  drop_reason reason = drop_reason::expired; ///< Why it was dropped.
};

///
/// Per-message options for com_prot::send().
///
struct send_options final
{
  channel_t channel = 0; ///< Priority, 0 the highest.
  ///
  /// Time the message may take to reach the peer; zero takes the channel's
  /// default deadline, which may itself be none. See docs/com_prot.md, "Time to live".
  ///
  std::chrono::milliseconds ttl{0};
};

} // namespace arude::net
