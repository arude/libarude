///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::net::com_prot and what configures and observes it: the channel and
/// session configuration, the received message, the statistics, and the
/// signals.
///
#pragma once

#include "arude/net/com_io.hpp"
#include "arude/net/com_prot_types.hpp"
#include "arude/signal_owner.hpp"
#include "arude/sigslot/sig.hpp"

#include <asio/any_io_executor.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <source_location>
#include <span>
#include <utility>
#include <vector>

namespace arude::net::detail
{

// The session engine, defined in src/net/com_prot.cpp. It is shared with the
// asynchronous operations it starts, which may outlive the com_prot that owns it.
class com_session;

// The engine of com_host, which hands sessions transports whose HELLO it has
// already read; see the friend declaration below.
class com_host_core;

// Only taken by reference here; the full type is in arude/net/detail/com_frame.hpp.
struct hello_frame;

} // namespace arude::net::detail

namespace arude::net
{

///
/// What a channel does with messages it cannot send yet.
///
enum class channel_policy : std::uint8_t
{
  ///
  /// Every message is kept until sent. If the queue overflows, the session
  /// closes with close_reason::queue_overflow rather than lose one silently.
  ///
  reliable,

  ///
  /// A queued message is replaced by a newer one with the same id, so only
  /// the latest of each is sent. For status and previews, where a stale value
  /// is worth nothing. A message already being sent is never replaced.
  ///
  latest_only
};

///
/// How one channel queues and times out what it sends.
///
struct channel_config final
{
  channel_policy policy = channel_policy::reliable;     ///< What the channel keeps of what it is given.
  std::size_t max_queued_bytes = std::size_t{1} << 20U; ///< Bodies queued but not yet started.
  std::chrono::milliseconds default_ttl{0};             ///< Deadline for messages sent without one; zero for none.
};

///
/// How a com_prot behaves. Sizes are bytes and apply to this side; the peer's
/// own limits arrive in the handshake.
///
struct com_prot_config final
{
  ///
  /// Largest frame accepted and sent, 64 to 32767. Smaller frames let a
  /// high-priority message overtake a large one sooner.
  ///
  std::size_t max_frame = 32767;

  ///
  /// Largest message body accepted. A larger one closes the session with
  /// close_reason::message_too_large; it protects the memory of a service.
  ///
  std::size_t max_message = std::size_t{16} << 20U;

  ///
  /// Unacknowledged bytes kept in flight, which is also the replay buffer.
  ///
  std::size_t window = std::size_t{1} << 20U;

  ///
  /// Most bytes of messages gathered into one write; at least one frame goes
  /// out whatever it is set to. Channels are prioritised when a write is put
  /// together, so a message on a higher channel waits for the write in
  /// progress. A fast link wants this large, for few system calls; a slow
  /// line wants it small, and at max_frame or below it is a frame at a time.
  ///
  std::size_t max_write_bytes = std::size_t{256} * 1024;

  ///
  /// Received bytes waiting for their handlers before reading pauses, which
  /// holds the peer back through the transport.
  ///
  std::size_t max_pending_delivery = std::size_t{4} << 20U;

  ///
  /// Keepalive interval wanted; zero for none. The session uses the smaller
  /// nonzero one of the two sides', and gives a link up after three silent intervals.
  ///
  std::chrono::milliseconds keepalive{1000};

  ///
  /// Host only: how long a session whose link was lost waits to be resumed.
  ///
  std::chrono::milliseconds grace{10000};

  ///
  /// How long a handshake may take.
  ///
  std::chrono::milliseconds handshake_timeout{5000};

  ///
  /// How long close() waits for queued messages to be acknowledged, and then
  /// for the peer to close the transport after the CLOSE frame.
  ///
  std::chrono::milliseconds close_timeout{2000};

  ///
  /// Offer the resume capability: a lost link suspends the session instead of
  /// ending it. A one-shot client has no use for it.
  ///
  bool resume = true;

  ///
  /// Offer the body_crc capability: every message carries a CRC-32C.
  ///
  bool body_crc = true;

  ///
  /// Per-channel queueing, indexed by channel.
  ///
  std::array<channel_config, channel_count> channels{};
};

///
/// A message as delivered to its handler, which owns it from then on.
///
struct received_message final
{
  channel_t channel = 0;       ///< Channel it came on.
  message_id_t id = 0;         ///< Its message id, which chose the handler.
  std::vector<std::byte> body; ///< Its body.
};

///
/// Counters and measurements of a session, for monitoring and logs.
///
struct com_stats final
{
  std::uint64_t messages_sent = 0;           ///< Messages whose last frame was written.
  std::uint64_t messages_received = 0;       ///< Messages reassembled, delivered or not.
  std::uint64_t bytes_sent = 0;              ///< Bytes written to transports, frames included.
  std::uint64_t bytes_received = 0;          ///< Bytes read from transports.
  std::uint64_t frames_replayed = 0;         ///< DATA frames written again after a resume.
  std::uint32_t resumes = 0;                 ///< Times a lost link was resumed.
  std::chrono::microseconds round_trip{0};   ///< Last keepalive round trip; zero before the first.
  std::chrono::microseconds clock_offset{0}; ///< Peer's system clock minus this one's, at the last keepalive.
};

///
/// The signals a com_prot emits, all from its handler executor and never two
/// at once, in order with the messages it delivers.
///
struct com_prot_signals final
{
  ///
  /// The session moved to another state.
  ///
  sigslot::sig<void(com_state)> on_state_changed;

  ///
  /// A handshake completed. False means a new session: whatever the peer
  /// knew of this side is gone, and the application starts from scratch.
  /// True means a lost link was resumed and nothing was lost.
  ///
  sigslot::sig<void(bool)> on_connected;

  ///
  /// The session ended.
  ///
  sigslot::sig<void(const close_info&)> on_closed;

  ///
  /// A message was not delivered.
  ///
  sigslot::sig<void(const dropped_message&)> on_message_dropped;
};

///
/// One end of a com_prot session: messages to and from one peer over a com_io.
/// docs/com_prot.md describes the protocol.
///
/// A com_prot runs on an Asio executor, as a strand over it, and starts no
/// threads. Give it its own io_context on its own thread for predictable
/// keepalive and acknowledgement latency, or a shared one to serve many
/// sessions from few threads. Handlers and signals run on the handler
/// executor, one at a time and in order; by default that is the I/O executor.
///
/// Every method may be called from any thread, handlers included.
///
/// A client calls connect() with a transport, and again with a new one to
/// resume after the state becomes com_state::suspended. A host calls host()
/// with each accepted transport. Messages sent before a session is
/// established are queued and go out once it is.
///
/// \code{.cpp}
/// auto prot = arude::net::com_prot{context.get_executor()};
/// prot.on_message(msg::reply, [](arude::net::received_message m) -> void { use(m.body); });
/// prot.connect(arude::net::socket_io::connect_tcp(context.get_executor(), "controller", "7000"));
/// prot.send(msg::request, encode(request), {.channel = 0, .ttl = std::chrono::seconds{2}});
/// \endcode
///
class com_prot final : public signal_owner<com_prot_signals>
{
  // A host serving many clients reads each HELLO itself, to find the session a
  // resuming client belongs to, and then hands the transport over. Nobody else
  // has a HELLO in hand, so the two methods for it are private.
  friend class detail::com_host_core;

public: // Typedefs
  ///
  /// Executor everything runs on.
  ///
  using executor_t = asio::any_io_executor;

  ///
  /// Receives the messages of one id.
  ///
  using handler_t = std::function<void(received_message)>;

public: // Structors
  ///
  /// Makes an idle com_prot whose handlers run on the I/O executor.
  /// \param io_executor Executor the protocol runs on.
  /// \param config Configuration.
  ///
  explicit com_prot(const executor_t& io_executor, const com_prot_config& config = {});

  ///
  /// Makes an idle com_prot whose handlers run on an executor of their own.
  /// A multi-threaded executor is fine: handlers still run one at a time.
  ///
  /// \param io_executor Executor the protocol runs on.
  /// \param handler_executor Executor handlers and signals run on.
  /// \param config Configuration.
  ///
  com_prot(const executor_t& io_executor, const executor_t& handler_executor, const com_prot_config& config = {});

  ///
  /// Closes the session at once, telling the peer the process is going away,
  /// and waits for a handler that is running to return, unless called from it.
  /// No handler or signal runs after this returns.
  ///
  ~com_prot() noexcept;

  com_prot(const com_prot&) = delete;
  com_prot(com_prot&&) = delete;

public: // Operators
  auto operator=(const com_prot&) -> com_prot& = delete;
  auto operator=(com_prot&&) -> com_prot& = delete;

public: // Methods
  ///
  /// Opens a session over a transport as its client, or resumes a suspended one.
  /// From com_state::idle or closed this starts a new session; from suspended
  /// it offers the session's token and resumes if the host still has it.
  ///
  /// \param io Connected transport.
  /// \param loc Call site, reported by the exception; leave defaulted.
  /// \throws arude::exception If the session is in another state, this is a
  ///         host, or io is null.
  ///
  auto connect(std::unique_ptr<com_io> io, std::source_location loc = std::source_location::current()) -> void;

  ///
  /// Accepts a session over a transport as its host.
  /// From com_state::idle or closed this waits for a new session; from
  /// suspended it resumes the session if the client offers its token, and
  /// starts a new one otherwise.
  ///
  /// \param io Accepted transport.
  /// \param loc Call site, reported by the exception; leave defaulted.
  /// \throws arude::exception If the session is in another state, this is a
  ///         client, or io is null.
  ///
  auto host(std::unique_ptr<com_io> io, std::source_location loc = std::source_location::current()) -> void;

  ///
  /// Ends the session on purpose; the peer will not try to resume it.
  /// Messages sent after this are dropped, until connect() or host() starts
  /// the next session. Closing a session that is not established ends it at
  /// once, whatever the mode.
  ///
  /// \param reason Reason given to the peer.
  /// \param mode Whether to deliver what is queued first.
  ///
  auto close(close_reason reason = close_reason::normal, close_mode mode = close_mode::flush) -> void;

  ///
  /// Queues a message for the peer.
  /// \param id Message id, which picks the peer's handler.
  /// \param body Message body, moved in and never copied.
  /// \param options Channel and deadline.
  /// \param loc Call site, reported by the exception; leave defaulted.
  /// \throws arude::exception If the id or channel is out of range.
  ///
  auto send(
    message_id_c auto id,
    std::vector<std::byte> body,
    const send_options& options = {},
    std::source_location loc = std::source_location::current()) -> void;

  ///
  /// Sets the handler for one message id, replacing any earlier one; an empty
  /// handler removes it. A message with no handler is reported to the peer and
  /// on on_message_dropped.
  ///
  /// \param id Message id.
  /// \param handler Handler, run on the handler executor.
  /// \param loc Call site, reported by the exception; leave defaulted.
  /// \throws arude::exception If the id is out of range.
  ///
  auto on_message(message_id_c auto id, handler_t handler, std::source_location loc = std::source_location::current())
    -> void;

  ///
  /// Changes how a channel queues; it applies to messages sent afterwards.
  /// \param channel Channel.
  /// \param config Its configuration.
  /// \param loc Call site, reported by the exception; leave defaulted.
  /// \throws arude::exception If the channel is out of range.
  ///
  auto channel_configuration(
    channel_c auto channel, const channel_config& config, std::source_location loc = std::source_location::current())
    -> void;

  ///
  /// Returns where the session is.
  /// \return The state.
  ///
  [[nodiscard]] auto state() const -> com_state;

  ///
  /// Returns which side this is.
  /// \return The role, none before connect() or host().
  ///
  [[nodiscard]] auto role() const -> com_role;

  ///
  /// Returns the counters and measurements.
  /// \return A snapshot.
  ///
  [[nodiscard]] auto stats() const -> com_stats;

  ///
  /// Returns the bytes queued on a channel and not yet started, for a producer to pace itself.
  /// \param channel Channel.
  /// \param loc Call site, reported by the exception; leave defaulted.
  /// \return Bytes queued.
  /// \throws arude::exception If the channel is out of range.
  ///
  [[nodiscard]] auto
  queued_bytes(channel_c auto channel, std::source_location loc = std::source_location::current()) const -> std::size_t;

private: // Methods
  ///
  /// Takes over a transport whose HELLO was already read, as host.
  /// Resumes the session if the HELLO offers its token, even if it is still
  /// connected over another transport, which is closed; starts a new one otherwise.
  ///
  /// \param io Accepted transport.
  /// \param hello The HELLO read from it.
  /// \param rest Bytes read from it after the HELLO, which the session takes
  ///        as though it had read them itself; copied.
  ///
  auto adopt(std::unique_ptr<com_io> io, const detail::hello_frame& hello, std::span<const std::byte> rest) -> void;

  ///
  /// Says whether this is the session a token names.
  /// \param token A token from a HELLO.
  /// \return True if the token is nonzero and this session's.
  ///
  [[nodiscard]] auto holds_token(std::span<const std::byte, 16> token) const -> bool;

  ///
  /// \see com_prot::send
  ///
  auto send_message(message_id_t id, std::vector<std::byte> body, const send_options& options, std::source_location loc)
    -> void;

  ///
  /// \see com_prot::on_message
  ///
  auto set_handler(message_id_t id, handler_t handler, std::source_location loc) -> void;

  ///
  /// \see com_prot::channel_configuration
  ///
  auto set_channel_config(channel_t channel, const channel_config& config, std::source_location loc) -> void;

  ///
  /// \see com_prot::queued_bytes
  ///
  [[nodiscard]] auto queued_on(channel_t channel, std::source_location loc) const -> std::size_t;

private: // Variables
  std::shared_ptr<detail::com_session> session_;
};

///
///
auto com_prot::send(
  const message_id_c auto id, std::vector<std::byte> body, const send_options& options, const std::source_location loc)
  -> void
{
  send_message(to_message_id(id), std::move(body), options, loc);
}

///
///
auto com_prot::on_message(const message_id_c auto id, handler_t handler, const std::source_location loc) -> void
{
  set_handler(to_message_id(id), std::move(handler), loc);
}

///
///
auto com_prot::channel_configuration(
  const channel_c auto channel, const channel_config& config, const std::source_location loc) -> void
{
  set_channel_config(to_channel(channel), config, loc);
}

///
///
auto com_prot::queued_bytes(const channel_c auto channel, const std::source_location loc) const -> std::size_t
{
  return queued_on(to_channel(channel), loc);
}

} // namespace arude::net
