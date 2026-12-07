///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::net::com_prot, and the arude::net::detail::com_session engine behind
/// it: the session state machine, framing, acknowledgement and replay,
/// keepalive, and delivery to handlers.
///

#include "arude/net/com_prot.hpp"

#include "arude/exception.hpp"
#include "arude/log.hpp"
#include "arude/net/com_io.hpp"
#include "arude/net/com_prot_types.hpp"
#include "arude/net/detail/callback_gate.hpp"
#include "arude/net/detail/com_frame.hpp"
#include "arude/net/detail/crc.hpp"

#include <asio/bind_executor.hpp>
#include <asio/buffer.hpp>
#include <asio/post.hpp>
#include <asio/steady_timer.hpp>
#include <asio/strand.hpp>
#include <asio/write.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <format>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace arude::net::detail
{

namespace
{

using clock_t = std::chrono::steady_clock;

///
/// Log channel for everything com_prot reports.
///
inline constexpr auto log_channel = std::string_view{"arude.net"};

///
/// Acknowledge after this many unacknowledged frames.
///
inline constexpr auto ack_frame_threshold = std::uint32_t{16};

///
/// Acknowledge after this many unacknowledged bytes.
///
inline constexpr auto ack_byte_threshold = std::size_t{64} * 1024;

///
/// Acknowledge this long after the first unacknowledged frame at the latest.
///
inline constexpr auto ack_delay = std::chrono::milliseconds{5};

///
/// Bytes read from the transport at a time; at least two of the largest frames.
///
inline constexpr auto rx_buffer_size = std::size_t{64} * 1024;

///
/// Most frames gathered into one write.
///
inline constexpr auto max_frames_per_write = std::size_t{64};

///
/// Silent keepalive intervals after which a link counts as dead.
///
inline constexpr auto dead_after_intervals = 3;

///
/// Events delivered per turn on the handler executor before yielding it.
///
inline constexpr auto events_per_turn = 64;

///
/// The low 16 bits of a counter, as a seq field carries them.
///
constexpr auto low16(const std::uint32_t value) -> std::uint16_t
{
  return static_cast<std::uint16_t>(value);
}

///
/// The system clock in microseconds since the epoch, as PING and PONG carry it.
///
auto system_time_us() -> std::uint64_t
{
  const auto now = std::chrono::system_clock::now().time_since_epoch();
  return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(now).count());
}

///
/// Milliseconds as a u32 field, saturating.
///
auto to_ms_field(const std::chrono::milliseconds value) -> std::uint32_t
{
  static constexpr auto max = std::chrono::milliseconds{std::numeric_limits<std::uint32_t>::max()};
  return static_cast<std::uint32_t>(std::clamp(value, std::chrono::milliseconds{0}, max).count());
}

///
/// What a CLOSE from the peer ends the session with. A reason this version
/// has no name for, or one that only ever arises locally and so cannot have
/// travelled, is reported as unknown, with its number ahead of the text.
///
auto peer_close(const close_frame& frame) -> close_info
{
  // The last of the reasons that travel; close_reason numbers the local ones from 64.
  static constexpr auto last_wire_reason = static_cast<std::uint8_t>(close_reason::queue_overflow);
  if(frame.reason <= last_wire_reason)
  {
    return {.reason = static_cast<close_reason>(frame.reason), .by_peer = true, .text = frame.text};
  }
  const auto number = static_cast<unsigned>(frame.reason);
  return {
    .reason = close_reason::unknown,
    .by_peer = true,
    .text = frame.text.empty() ? std::format("reason {}", number) : std::format("reason {}: {}", number, frame.text)};
}

///
/// Makes a random, nonzero session token.
///
auto make_token() -> session_token_t
{
  auto device = std::random_device{};
  auto token = session_token_t{};
  for(auto chunk = std::size_t{0}; chunk < token.size(); chunk += sizeof(std::uint32_t))
  {
    const auto bytes = encode_u32(device());
    std::ranges::copy(bytes, std::next(token.begin(), static_cast<std::ptrdiff_t>(chunk)));
  }
  // An all-zero token asks for a new session, so it cannot be issued.
  token.front() |= std::byte{1};
  return token;
}

///
/// A message waiting to be sent, or being sent, and the frames' shared view of it.
///
struct out_message final
{
  std::vector<std::byte> body;
  message_id_t id = 0;
  channel_t channel = 0;
  std::optional<clock_t::time_point> deadline;
  std::uint32_t crc = 0;
  std::size_t offset = 0; ///< Bytes of the body already cut into frames.
};

using out_sptr_t = std::shared_ptr<out_message>;

///
/// A DATA frame that was cut and not yet acknowledged; the replay buffer holds these.
///
struct sent_frame final
{
  out_sptr_t message;
  std::size_t offset = 0; ///< Where its payload starts in the body.
  std::size_t length = 0; ///< Payload bytes, deadline and trailer excluded.
  frame_header header;
  bool trailer = false; ///< Carries the body CRC.
  std::size_t wire_size = 0;
};

///
/// Everything one write puts on the wire, kept alive until it completes.
/// Deques, so that buffers may point into elements as more are added.
///
struct write_batch final
{
  std::deque<std::vector<std::byte>> controls;
  std::deque<std::array<std::byte, header_size + ttl_field_size>> prefixes;
  std::deque<std::array<std::byte, crc_trailer_size>> trailers;
  std::vector<out_sptr_t> messages;
  std::vector<asio::const_buffer> buffers;
  std::size_t bytes = 0;
  std::size_t frames = 0;
  std::uint64_t messages_completed = 0;
  std::uint64_t frames_replayed = 0;
  bool has_close = false;
};

///
/// A control frame waiting to be written, encoded only then so its seq is current.
///
using control_t = std::variant<hello_frame, hello_ack_frame, ping_frame, pong_frame, close_frame, error_frame>;

///
/// A message being reassembled on one channel.
///
struct reassembly final
{
  bool active = false;
  message_id_t id = 0;
  std::vector<std::byte> body;
  std::optional<clock_t::time_point> deadline;
  crc32c crc;
};

///
/// Something for the handler executor to do, and the received bytes it accounts for.
///
struct event final
{
  std::function<void()> run;
  std::size_t bytes = 0;
};

///
/// What the session timer is currently timing.
///
enum class session_timer_purpose : std::uint8_t
{
  handshake,
  grace,
  flush,
  linger
};

} // namespace

///
/// The engine behind a com_prot.
///
/// The protocol state lives on a strand over the I/O executor and is touched
/// nowhere else. The public methods are safe from any thread: the send queues,
/// handlers, channel configuration and statistics have mutexes of their own,
/// and everything else is posted to the strand. Asynchronous operations hold a
/// shared_ptr to the engine and the number of the link they were started on,
/// so a completion from a link already replaced is recognised and ignored.
///
/// Handlers and signals run on the handler executor through one queue drained
/// by one task at a time, so they never overlap and keep their order.
///
class com_session final : public std::enable_shared_from_this<com_session>
{
public: // Structors
  ///
  /// Makes an idle engine.
  /// \param io_executor Executor the protocol runs on.
  /// \param handler_executor Executor handlers and signals run on.
  /// \param config Configuration, clamped to what the format allows.
  /// \param signals The owner's signals; valid until detach().
  ///
  com_session(
    const asio::any_io_executor& io_executor,
    asio::any_io_executor handler_executor,
    const com_prot_config& config,
    com_prot_signals& signals);

public: // Methods
  ///
  /// \see com_prot::connect and com_prot::host
  ///
  auto start(com_role role, std::unique_ptr<com_io> io, std::source_location loc) -> void;

  ///
  /// \see com_prot::close
  ///
  auto close(close_reason reason, bool flush) -> void;

  ///
  /// \see com_prot::send
  ///
  auto send(message_id_t id, std::vector<std::byte> body, const send_options& options) -> void;

  ///
  /// \see com_prot::on_message
  ///
  auto set_handler(message_id_t id, com_prot::handler_t handler) -> void;

  ///
  /// \see com_prot::channel_configuration
  ///
  auto set_channel_config(channel_t channel, const channel_config& config) -> void;

  ///
  /// \see com_prot::state
  ///
  [[nodiscard]] auto state() const -> com_state;

  ///
  /// \see com_prot::role
  ///
  [[nodiscard]] auto role() const -> com_role;

  ///
  /// \see com_prot::stats
  ///
  [[nodiscard]] auto stats() const -> com_stats;

  ///
  /// \see com_prot::queued_bytes
  ///
  [[nodiscard]] auto queued_bytes(channel_t channel) const -> std::size_t;

  ///
  /// Stops all calls into the owner, waiting for one in progress unless it is this thread's.
  ///
  auto detach() noexcept -> void;

  ///
  /// \see com_prot::adopt
  ///
  auto adopt(std::unique_ptr<com_io> io, const hello_frame& hello, std::span<const std::byte> rest) -> void;

  ///
  /// \see com_prot::holds_token
  ///
  [[nodiscard]] auto holds_token(std::span<const std::byte, 16> token) const -> bool;

private: // Methods: links and states
  auto begin_link(com_role role, std::unique_ptr<com_io> io) -> void;
  auto adopt_link(std::unique_ptr<com_io> io, const hello_frame& hello, std::span<const std::byte> rest) -> void;
  auto set_token(const session_token_t& token) -> void;
  auto drop_link() -> void;
  auto reset_session(std::optional<drop_reason> discard) -> void;
  auto set_state(com_state next) -> void;
  auto suspend(std::string_view why) -> void;
  auto on_link_failed(std::string_view why) -> void;
  auto fail_handshake(std::string_view why) -> void;
  auto fail(close_reason reason, std::string_view why) -> void;
  auto close_on_strand(close_reason reason, bool flush, std::string_view why) -> void;
  auto queue_close() -> void;
  [[nodiscard]] auto flush_complete() -> bool;
  auto check_flush_complete() -> void;
  auto finish_close(close_info info) -> void;
  auto become_connected(bool resumed) -> void;
  auto negotiate(std::uint16_t peer_max_frame, std::uint32_t peer_max_message, std::uint32_t peer_keepalive_ms) -> void;
  [[nodiscard]] auto our_capabilities() const -> std::uint32_t;
  [[nodiscard]] auto adopt_peer_rx(std::uint32_t peer_rx) -> bool;

private: // Methods: receiving
  auto start_read() -> void;
  auto on_read(std::uint64_t link, std::error_code ec, std::size_t bytes) -> void;
  auto resume_reading() -> void;
  auto process_input() -> void;
  auto handle_frame(const frame_header& header, std::span<const std::byte> payload) -> void;
  auto handle_handshake_frame(const frame_header& header, std::span<const std::byte> payload) -> void;
  auto accept_hello(const hello_frame& hello) -> void;
  auto accept_hello_ack(const hello_ack_frame& ack) -> void;
  auto handle_control(const frame_header& header, std::span<const std::byte> payload) -> void;
  auto handle_data(const frame_header& header, std::span<const std::byte> payload) -> void;
  auto count_rx_frame(std::size_t bytes) -> void;
  auto on_ack(std::uint32_t peer_rx) -> void;
  auto on_pong(const pong_frame& pong) -> void;
  auto on_peer_error(const error_frame& error) -> void;

private: // Methods: sending
  auto wake_tx() -> void;
  auto pump_tx() -> void;
  auto append_control(write_batch& batch, control_t control) -> void;
  auto append_data(write_batch& batch) -> void;
  static auto append_frame(write_batch& batch, const sent_frame& frame) -> void;
  [[nodiscard]] auto make_frame() -> bool;
  [[nodiscard]] auto take_next(channel_t channel) -> out_sptr_t;
  auto on_write(std::uint64_t link, const write_batch& batch, std::error_code ec, std::size_t bytes) -> void;
  auto report_unknown(channel_t channel, message_id_t id) -> void;

private: // Methods: timers
  auto arm_session_timer(clock_t::time_point when, session_timer_purpose purpose) -> void;
  auto cancel_session_timer() -> void;
  auto on_session_timer(std::uint64_t generation, std::error_code ec) -> void;
  auto arm_ack_timer() -> void;
  auto arm_keepalive() -> void;
  auto on_keepalive(std::uint64_t link, std::error_code ec) -> void;

private: // Methods: delivery
  auto enqueue_event(std::function<void()> run, std::size_t bytes = 0) -> void;
  auto drain() -> void;
  auto run_event(const std::function<void()>& run) -> void;
  auto deliver(channel_t channel, message_id_t id, std::vector<std::byte> body) -> void;
  auto dispatch(received_message message) -> void;
  auto emit_dropped(channel_t channel, message_id_t id, drop_reason reason) -> void;

private: // Variables: fixed
  asio::strand<asio::any_io_executor> strand_;
  asio::any_io_executor handler_executor_;
  com_prot_config config_;
  com_prot_signals* signals_;

private: // Variables: shared, each with its own guard
  std::atomic<com_state> state_{com_state::idle};
  std::atomic<com_role> role_{com_role::none};
  std::atomic<bool> tx_wake_posted_{false};
  std::atomic<bool> rx_paused_{false};
  // Set between connect() or host() and the strand taking the transport, so
  // that a message sent right behind them is queued for the session to come.
  std::atomic<bool> starting_{false};

  mutable std::mutex queue_mutex_;
  std::array<std::deque<out_sptr_t>, channel_count> queued_;
  std::array<std::size_t, channel_count> queued_bytes_{};
  std::array<channel_config, channel_count> channels_;

  std::mutex handler_mutex_;
  std::unordered_map<message_id_t, std::shared_ptr<com_prot::handler_t>> handlers_;

  mutable std::mutex stats_mutex_;
  com_stats stats_;

  std::mutex event_mutex_;
  std::deque<event> events_;
  std::size_t pending_delivery_bytes_ = 0;
  bool drain_posted_ = false;

  callback_gate gate_;

  mutable std::mutex token_mutex_;
  session_token_t published_token_{};

private: // Variables: the session, on the strand
  session_token_t token_{};
  bool established_ = false;
  bool resuming_ = false;
  std::uint32_t capabilities_ = 0;
  // Largest frame sent: the smaller of what the peer accepts and this side's own limit.
  std::size_t tx_max_frame_ = min_frame_size_limit;
  std::size_t peer_max_message_ = 0;
  std::chrono::milliseconds keepalive_{0};
  std::chrono::milliseconds grace_{0};
  clock_t::time_point grace_deadline_;
  close_info pending_close_;
  bool flushing_ = false;
  bool close_queued_ = false;

private: // Variables: the link, on the strand
  std::unique_ptr<com_io> io_;
  std::uint64_t link_ = 0;
  bool reading_ = false;
  bool writing_ = false;
  bool handshaken_ = false;
  bool rx_discard_ = false;
  clock_t::time_point last_rx_;
  clock_t::time_point last_tx_;
  asio::steady_timer session_timer_;
  session_timer_purpose session_timer_purpose_ = session_timer_purpose::handshake;
  std::uint64_t session_timer_generation_ = 0;
  asio::steady_timer ack_timer_;
  bool ack_timer_armed_ = false;
  asio::steady_timer keepalive_timer_;
  std::uint32_t ping_nonce_ = 0;
  clock_t::time_point ping_sent_;
  std::uint64_t ping_sent_us_ = 0;

private: // Variables: sending, on the strand
  std::deque<control_t> control_;
  std::array<out_sptr_t, channel_count> current_{};
  std::deque<sent_frame> replay_;
  std::uint32_t tx_frames_ = 0;
  std::uint32_t tx_acked_ = 0;
  std::uint32_t next_write_frame_ = 0;
  std::uint32_t frames_ever_written_ = 0;
  std::size_t unacked_bytes_ = 0;

private: // Variables: receiving, on the strand
  std::vector<std::byte> rx_buffer_;
  std::size_t rx_begin_ = 0;
  std::size_t rx_end_ = 0;
  std::uint32_t rx_frames_ = 0;
  std::uint32_t acked_rx_ = 0;
  std::uint32_t rx_unacked_frames_ = 0;
  std::size_t rx_unacked_bytes_ = 0;
  bool ack_due_ = false;
  std::array<reassembly, channel_count> reassembly_{};
};

///
///
com_session::com_session(
  const asio::any_io_executor& io_executor,
  asio::any_io_executor handler_executor,
  const com_prot_config& config,
  com_prot_signals& signals)
  : strand_{asio::make_strand(io_executor)}
  , handler_executor_{std::move(handler_executor)}
  , config_{config}
  , signals_{&signals}
  , channels_{config.channels}
  , session_timer_{strand_}
  , ack_timer_{strand_}
  , keepalive_timer_{strand_}
  , rx_buffer_(std::max(rx_buffer_size, 2 * max_frame_size))
{
  config_.max_frame = std::clamp(config_.max_frame, min_frame_size_limit, max_frame_size);
  config_.max_message = std::min(config_.max_message, std::size_t{std::numeric_limits<std::uint32_t>::max()});
  config_.window = std::max(config_.window, config_.max_frame);
  config_.max_write_bytes = std::max(config_.max_write_bytes, std::size_t{1});
}

///
///
auto com_session::start(const com_role role, std::unique_ptr<com_io> io, const std::source_location loc) -> void
{
  const auto verb = role == com_role::client ? std::string_view{"connect"} : std::string_view{"host"};
  if(!io)
  {
    throw exception<>{std::format("com_prot: {} was given no transport", verb), loc};
  }
  auto expected = com_role::none;
  if(!role_.compare_exchange_strong(expected, role) && expected != role)
  {
    throw exception<>{std::format("com_prot: a {} cannot {}", expected, verb), loc};
  }
  const auto current = state_.load();
  if(current != com_state::idle && current != com_state::closed && current != com_state::suspended)
  {
    throw exception<>{std::format("com_prot: cannot {} while {}", verb, current), loc};
  }
  starting_ = true;
  asio::post(
    strand_,
    [self = shared_from_this(), role, io = std::move(io)] mutable -> void { self->begin_link(role, std::move(io)); });
}

///
///
auto com_session::close(const close_reason reason, const bool flush) -> void
{
  asio::post(
    strand_,
    [self = shared_from_this(), reason, flush] -> void
    { self->close_on_strand(reason, flush, "closed by the application"); });
}

///
///
auto com_session::send(const message_id_t id, std::vector<std::byte> body, const send_options& options) -> void
{
  const auto current = state_.load();
  if((current == com_state::closing || current == com_state::closed) && !starting_.load())
  {
    emit_dropped(options.channel, id, drop_reason::not_connected);
    return;
  }
  auto message =
    std::make_shared<out_message>(out_message{.body = std::move(body), .id = id, .channel = options.channel});
  auto overflow = false;
  {
    const auto lock = std::scoped_lock{queue_mutex_};
    const auto& config = channels_.at(options.channel);
    const auto ttl = options.ttl.count() > 0 ? options.ttl : config.default_ttl;
    if(ttl.count() > 0)
    {
      message->deadline = clock_t::now() + ttl;
    }
    auto& queue = queued_.at(options.channel);
    auto& bytes = queued_bytes_.at(options.channel);
    const auto size = message->body.size();
    auto replaced = false;
    if(config.policy == channel_policy::latest_only)
    {
      const auto same =
        std::ranges::find_if(queue, [id](const out_sptr_t& queued) -> bool { return queued->id == id; });
      if(same != queue.end())
      {
        bytes = bytes - (*same)->body.size() + size;
        *same = std::move(message);
        replaced = true;
      }
    }
    if(!replaced)
    {
      // A message larger than the whole queue is still accepted into an
      // empty one; otherwise it could never be sent at all.
      overflow = !queue.empty() && bytes + size > config.max_queued_bytes;
      if(!overflow)
      {
        bytes += size;
        queue.push_back(std::move(message));
      }
    }
  }
  if(overflow)
  {
    emit_dropped(options.channel, id, drop_reason::queue_overflow);
    asio::post(
      strand_,
      [self = shared_from_this(), channel = options.channel] -> void
      {
        self->close_on_strand(
          close_reason::queue_overflow,
          false,
          std::format("the send queue of channel {} overflowed", static_cast<unsigned>(channel)));
      });
    return;
  }
  wake_tx();
}

///
///
auto com_session::set_handler(const message_id_t id, com_prot::handler_t handler) -> void
{
  const auto lock = std::scoped_lock{handler_mutex_};
  if(handler)
  {
    handlers_.insert_or_assign(id, std::make_shared<com_prot::handler_t>(std::move(handler)));
  }
  else
  {
    handlers_.erase(id);
  }
}

///
///
auto com_session::set_channel_config(const channel_t channel, const channel_config& config) -> void
{
  const auto lock = std::scoped_lock{queue_mutex_};
  channels_.at(channel) = config;
}

///
///
auto com_session::state() const -> com_state
{
  return state_.load();
}

///
///
auto com_session::role() const -> com_role
{
  return role_.load();
}

///
///
auto com_session::stats() const -> com_stats
{
  const auto lock = std::scoped_lock{stats_mutex_};
  return stats_;
}

///
///
auto com_session::queued_bytes(const channel_t channel) const -> std::size_t
{
  const auto lock = std::scoped_lock{queue_mutex_};
  return queued_bytes_.at(channel);
}

///
///
auto com_session::detach() noexcept -> void
{
  gate_.close();
}

///
///
auto com_session::adopt(std::unique_ptr<com_io> io, const hello_frame& hello, const std::span<const std::byte> rest)
  -> void
{
  auto expected = com_role::none;
  role_.compare_exchange_strong(expected, com_role::host);
  asio::post(
    strand_,
    [self = shared_from_this(),
     io = std::move(io),
     hello,
     rest = std::vector<std::byte>{rest.begin(), rest.end()}] mutable -> void
    { self->adopt_link(std::move(io), hello, rest); });
}

///
///
auto com_session::holds_token(const std::span<const std::byte, 16> token) const -> bool
{
  const auto lock = std::scoped_lock{token_mutex_};
  return published_token_ != session_token_t{} && std::ranges::equal(published_token_, token);
}

// ---- Links and states ----

///
///
auto com_session::begin_link(const com_role role, std::unique_ptr<com_io> io) -> void
{
  starting_ = false;
  const auto current = state_.load();
  if(current != com_state::idle && current != com_state::closed && current != com_state::suspended)
  {
    ARUDE_LOGW(log_channel, "com_prot: refused {} while {}", io->description(), current);
    io->close();
    return;
  }
  resuming_ = current == com_state::suspended;
  if(!resuming_)
  {
    reset_session(std::nullopt);
  }
  drop_link();
  io_ = std::move(io);
  ARUDE_LOGD(
    log_channel, "com_prot: {} over {}", role == com_role::client ? "connecting" : "hosting", io_->description());
  set_state(com_state::handshaking);
  arm_session_timer(clock_t::now() + config_.handshake_timeout, session_timer_purpose::handshake);
  start_read();
  if(role == com_role::client)
  {
    control_.emplace_back(
      hello_frame{
        .version = protocol_version,
        .capabilities = our_capabilities(),
        .token = token_,
        .rx_frames = rx_frames_,
        .max_frame = static_cast<std::uint16_t>(config_.max_frame),
        .max_message = static_cast<std::uint32_t>(config_.max_message),
        .keepalive_ms = to_ms_field(config_.keepalive)});
    pump_tx();
  }
}

///
///
auto com_session::adopt_link(
  std::unique_ptr<com_io> io, const hello_frame& hello, const std::span<const std::byte> rest) -> void
{
  const auto current = state_.load();
  if(current == com_state::closing)
  {
    ARUDE_LOGW(log_channel, "com_prot: refused {} while closing", io->description());
    io->close();
    return;
  }
  // A session that is established, whatever its link is doing, may be resumed;
  // that includes taking it over from a link that still looks alive.
  resuming_ = established_;
  if(!established_)
  {
    reset_session(std::nullopt);
  }
  drop_link();
  io_ = std::move(io);
  ARUDE_LOGD(log_channel, "com_prot: hosting over {}", io_->description());
  set_state(com_state::handshaking);
  // What whoever read the HELLO read beyond it comes first, as though read here.
  const auto taken = rest.first(std::min(rest.size(), rx_buffer_.size()));
  std::ranges::copy(taken, rx_buffer_.begin());
  rx_end_ = taken.size();
  const auto link = link_;
  accept_hello(hello);
  if(link != link_)
  {
    return;
  }
  process_input();
  if(link != link_)
  {
    return;
  }
  if(rx_discard_)
  {
    rx_begin_ = 0;
    rx_end_ = 0;
  }
  start_read();
  pump_tx();
}

///
///
auto com_session::set_token(const session_token_t& token) -> void
{
  token_ = token;
  const auto lock = std::scoped_lock{token_mutex_};
  published_token_ = token;
}

///
///
auto com_session::drop_link() -> void
{
  if(io_)
  {
    io_->close();
    io_.reset();
  }
  ++link_;
  reading_ = false;
  writing_ = false;
  handshaken_ = false;
  rx_discard_ = false;
  rx_paused_ = false;
  rx_begin_ = 0;
  rx_end_ = 0;
  control_.clear();
  close_queued_ = false;
  ack_due_ = false;
  ack_timer_armed_ = false;
  ack_timer_.cancel();
  keepalive_timer_.cancel();
  // Whatever the old link carried beyond the last acknowledgement may not have
  // arrived, so it is written again; a resume moves this to the peer's count.
  next_write_frame_ = tx_acked_;
  last_rx_ = clock_t::now();
  last_tx_ = last_rx_;
}

///
///
auto com_session::reset_session(const std::optional<drop_reason> discard) -> void
{
  set_token({});
  established_ = false;
  capabilities_ = 0;
  replay_.clear();
  current_ = {};
  tx_frames_ = 0;
  tx_acked_ = 0;
  next_write_frame_ = 0;
  frames_ever_written_ = 0;
  unacked_bytes_ = 0;
  rx_frames_ = 0;
  acked_rx_ = 0;
  rx_unacked_frames_ = 0;
  rx_unacked_bytes_ = 0;
  for(auto& r : reassembly_)
  {
    r = reassembly{};
  }
  if(!discard)
  {
    return;
  }
  // Taken out under the lock and reported after it. Only what was never
  // started is reported: of a message already cut into frames the peer may
  // hold some, or all.
  auto discarded = std::array<std::deque<out_sptr_t>, channel_count>{};
  {
    const auto lock = std::scoped_lock{queue_mutex_};
    discarded.swap(queued_);
    queued_bytes_ = {};
  }
  for(const auto& queue : discarded)
  {
    for(const auto& message : queue)
    {
      emit_dropped(message->channel, message->id, *discard);
    }
  }
}

///
///
auto com_session::set_state(const com_state next) -> void
{
  if(state_.exchange(next) == next)
  {
    return;
  }
  ARUDE_LOGD(log_channel, "com_prot: {}", next);
  enqueue_event([this, next] -> void { signals_->on_state_changed(next); });
}

///
///
auto com_session::suspend(const std::string_view why) -> void
{
  drop_link();
  if(clock_t::now() >= grace_deadline_)
  {
    finish_close({.reason = close_reason::session_expired, .text = std::string{why}});
    return;
  }
  ARUDE_LOGI(log_channel, "com_prot: link lost ({}), session suspended", why);
  set_state(com_state::suspended);
  arm_session_timer(grace_deadline_, session_timer_purpose::grace);
}

///
///
auto com_session::on_link_failed(const std::string_view why) -> void
{
  switch(state_.load())
  {
  case com_state::closing: finish_close(pending_close_); break;
  case com_state::handshaking: fail_handshake(why); break;
  case com_state::connected:
    if((capabilities_ & capability_resume) != 0 && established_)
    {
      grace_deadline_ = clock_t::now() + grace_;
      suspend(why);
    }
    else
    {
      finish_close({.reason = close_reason::link_lost, .text = std::string{why}});
    }
    break;
  default: break;
  }
}

///
///
auto com_session::fail_handshake(const std::string_view why) -> void
{
  ARUDE_LOGW(log_channel, "com_prot: handshake failed: {}", why);
  if(resuming_)
  {
    // The session is still there to be resumed over yet another link, for
    // what is left of the grace period.
    suspend(why);
    return;
  }
  finish_close({.reason = close_reason::handshake_failed, .text = std::string{why}});
}

///
///
auto com_session::fail(const close_reason reason, const std::string_view why) -> void
{
  ARUDE_LOGW(log_channel, "com_prot: closing, {}: {}", reason, why);
  if(state_.load() == com_state::handshaking)
  {
    fail_handshake(why);
    return;
  }
  // What follows a frame that made no sense makes none either, so it is read
  // only to notice the peer closing, and thrown away.
  rx_discard_ = true;
  if(close_queued_)
  {
    // A CLOSE is already on its way, perhaps behind a write in progress, and
    // carries its own reason; the session ends with that one.
    return;
  }
  pending_close_ = close_info{.reason = reason, .text = std::string{why}};
  set_state(com_state::closing);
  control_.clear();
  queue_close();
}

///
///
auto com_session::close_on_strand(const close_reason reason, const bool flush, const std::string_view why) -> void
{
  switch(state_.load())
  {
  case com_state::handshaking:
    // A client has sent its HELLO, and the host may already count the session
    // as established; a CLOSE spares it waiting out a grace period for nothing.
    if(role_.load() == com_role::client)
    {
      pending_close_ = close_info{.reason = reason, .text = std::string{why}};
      set_state(com_state::closing);
      queue_close();
      break;
    }
    finish_close({.reason = reason, .text = std::string{why}});
    break;
  case com_state::idle:
  case com_state::suspended: finish_close({.reason = reason, .text = std::string{why}}); break;
  case com_state::connected:
    pending_close_ = close_info{.reason = reason, .text = std::string{why}};
    set_state(com_state::closing);
    if(flush)
    {
      flushing_ = true;
      arm_session_timer(clock_t::now() + config_.close_timeout, session_timer_purpose::flush);
      check_flush_complete();
    }
    else
    {
      queue_close();
    }
    break;
  case com_state::closing:
    // An immediate close overtakes a flushing one, and its reason is the one given.
    if(flushing_ && !flush)
    {
      pending_close_ = close_info{.reason = reason, .text = std::string{why}};
      queue_close();
    }
    break;
  case com_state::closed: break;
  }
}

///
///
auto com_session::queue_close() -> void
{
  if(close_queued_)
  {
    return;
  }
  flushing_ = false;
  close_queued_ = true;
  control_.emplace_back(
    close_frame{.reason = static_cast<std::uint8_t>(pending_close_.reason), .text = pending_close_.text});
  cancel_session_timer();
  pump_tx();
}

///
///
auto com_session::flush_complete() -> bool
{
  if(!flushing_ ||
     tx_acked_ != tx_frames_ ||
     std::ranges::any_of(current_, [](const out_sptr_t& m) -> bool { return m != nullptr; }))
  {
    return false;
  }
  const auto lock = std::scoped_lock{queue_mutex_};
  return std::ranges::none_of(queued_, [](const std::deque<out_sptr_t>& q) -> bool { return !q.empty(); });
}

///
///
auto com_session::check_flush_complete() -> void
{
  if(flush_complete())
  {
    queue_close();
  }
}

///
///
auto com_session::finish_close(close_info info) -> void
{
  drop_link();
  cancel_session_timer();
  reset_session(drop_reason::not_connected);
  flushing_ = false;
  resuming_ = false;
  ARUDE_LOGD(log_channel, "com_prot: closed, {}{}: {}", info.reason, info.by_peer ? " by the peer" : "", info.text);
  set_state(com_state::closed);
  enqueue_event([this, info = std::move(info)] -> void { signals_->on_closed(info); });
}

///
///
auto com_session::become_connected(const bool resumed) -> void
{
  cancel_session_timer();
  resuming_ = false;
  established_ = true;
  handshaken_ = true;
  set_state(com_state::connected);
  if(resumed)
  {
    const auto lock = std::scoped_lock{stats_mutex_};
    ++stats_.resumes;
  }
  enqueue_event([this, resumed] -> void { signals_->on_connected(resumed); });
  arm_keepalive();
  pump_tx();
}

///
///
auto com_session::negotiate(
  const std::uint16_t peer_max_frame, const std::uint32_t peer_max_message, const std::uint32_t peer_keepalive_ms)
  -> void
{
  tx_max_frame_ = std::min({std::size_t{peer_max_frame}, max_frame_size, config_.max_frame});
  peer_max_message_ = peer_max_message;
  const auto ours = config_.keepalive;
  const auto theirs = std::chrono::milliseconds{peer_keepalive_ms};
  if(ours.count() == 0 || theirs.count() == 0)
  {
    keepalive_ = std::max(ours, theirs);
  }
  else
  {
    keepalive_ = std::min(ours, theirs);
  }
}

///
///
auto com_session::our_capabilities() const -> std::uint32_t
{
  auto capabilities = std::uint32_t{0};
  if(config_.resume && (role_.load() == com_role::client || config_.grace.count() > 0))
  {
    capabilities |= capability_resume;
  }
  if(config_.body_crc)
  {
    capabilities |= capability_body_crc;
  }
  return capabilities;
}

///
///
auto com_session::adopt_peer_rx(const std::uint32_t peer_rx) -> bool
{
  // The peer cannot hold less than it acknowledged, nor more than was sent.
  if(serial_after(tx_acked_, peer_rx) || serial_after(peer_rx, tx_frames_))
  {
    return false;
  }
  while(tx_acked_ != peer_rx)
  {
    unacked_bytes_ -= replay_.front().wire_size;
    replay_.pop_front();
    ++tx_acked_;
  }
  next_write_frame_ = tx_acked_;
  return true;
}

// ---- Receiving ----

///
///
auto com_session::start_read() -> void
{
  if(reading_ || rx_paused_ || !io_)
  {
    return;
  }
  if(rx_begin_ != 0)
  {
    std::memmove(
      rx_buffer_.data(), std::next(rx_buffer_.data(), static_cast<std::ptrdiff_t>(rx_begin_)), rx_end_ - rx_begin_);
    rx_end_ -= rx_begin_;
    rx_begin_ = 0;
  }
  reading_ = true;
  io_->async_read_some(
    asio::buffer(std::span{rx_buffer_}.subspan(rx_end_)),
    asio::bind_executor(
      strand_,
      [self = shared_from_this(), link = link_](const std::error_code ec, const std::size_t bytes) -> void
      { self->on_read(link, ec, bytes); }));
}

///
///
auto com_session::on_read(const std::uint64_t link, const std::error_code ec, const std::size_t bytes) -> void
{
  if(link != link_)
  {
    return;
  }
  reading_ = false;
  if(ec)
  {
    on_link_failed(ec.message());
    return;
  }
  rx_end_ += bytes;
  last_rx_ = clock_t::now();
  {
    const auto lock = std::scoped_lock{stats_mutex_};
    stats_.bytes_received += bytes;
  }
  process_input();
  if(link != link_)
  {
    return;
  }
  if(rx_discard_)
  {
    rx_begin_ = 0;
    rx_end_ = 0;
  }
  {
    const auto lock = std::scoped_lock{event_mutex_};
    if(pending_delivery_bytes_ > config_.max_pending_delivery)
    {
      rx_paused_ = true;
    }
  }
  start_read();
  pump_tx();
}

///
///
auto com_session::resume_reading() -> void
{
  if(rx_paused_.exchange(false))
  {
    last_rx_ = clock_t::now();
    start_read();
  }
}

///
///
auto com_session::process_input() -> void
{
  const auto link = link_;
  while(link == link_ && !rx_discard_ && rx_end_ - rx_begin_ >= header_size)
  {
    const auto available = std::span{rx_buffer_}.subspan(rx_begin_, rx_end_ - rx_begin_);
    const auto header = decode_header(available.first<header_size>());
    if(!header || header->length > config_.max_frame)
    {
      if(state_.load() == com_state::handshaking)
      {
        // Before the handshake, hunt for a header one byte at a time, past
        // whatever a serial line left behind.
        ++rx_begin_;
        continue;
      }
      fail(close_reason::protocol_error, header ? "frame larger than allowed" : "frame header CRC mismatch");
      return;
    }
    if(available.size() < header->length)
    {
      return;
    }
    rx_begin_ += header->length;
    handle_frame(*header, available.subspan(header_size, header->length - header_size));
  }
}

///
///
auto com_session::handle_frame(const frame_header& header, const std::span<const std::byte> payload) -> void
{
  const auto current = state_.load();
  if(current == com_state::handshaking)
  {
    handle_handshake_frame(header, payload);
    return;
  }
  if(current != com_state::connected && current != com_state::closing)
  {
    return;
  }
  if(!handshaken_)
  {
    // Closing before the handshake completed, as a client closed while it
    // waited for the HELLO_ACK: nothing was agreed over this link, so the
    // answer that still arrives means nothing here. Only the peer's own
    // CLOSE does.
    if(header.control && static_cast<control_type>(header.id) == control_type::close)
    {
      finish_close(peer_close(parse_close(payload).value_or(close_frame{})));
    }
    return;
  }
  if(header.control)
  {
    handle_control(header, payload);
    return;
  }
  handle_data(header, payload);
}

///
///
auto com_session::handle_handshake_frame(const frame_header& header, const std::span<const std::byte> payload) -> void
{
  if(!header.control)
  {
    fail_handshake("DATA frame before the handshake");
    return;
  }
  const auto type = static_cast<control_type>(header.id);
  if(role_.load() == com_role::host)
  {
    const auto hello = type == control_type::hello ? parse_hello(payload) : std::nullopt;
    if(!hello)
    {
      fail_handshake("expected a HELLO");
      return;
    }
    accept_hello(*hello);
    return;
  }
  if(type == control_type::close)
  {
    finish_close(peer_close(parse_close(payload).value_or(close_frame{})));
    return;
  }
  const auto ack = type == control_type::hello_ack ? parse_hello_ack(payload) : std::nullopt;
  if(!ack)
  {
    fail_handshake("expected a HELLO_ACK");
    return;
  }
  accept_hello_ack(*ack);
}

///
///
auto com_session::accept_hello(const hello_frame& hello) -> void
{
  if(hello.version < 1)
  {
    pending_close_ = close_info{.reason = close_reason::version_unsupported, .text = "no protocol version in common"};
    set_state(com_state::closing);
    queue_close();
    return;
  }
  if(hello.max_frame < min_frame_size_limit)
  {
    fail_handshake("the client's frame limit is below the minimum");
    return;
  }
  const auto capabilities = hello.capabilities & our_capabilities();
  const auto offered_ours = established_ && token_ != session_token_t{} && hello.token == token_;
  const auto resumed = offered_ours && (capabilities & capability_resume) != 0 && adopt_peer_rx(hello.rx_frames);
  if(!resumed)
  {
    // A client that does not know this session, or a resume that cannot be
    // honoured: a new session, and the old one's queues are of no use to it.
    reset_session(established_ ? std::optional{drop_reason::session_reset} : std::nullopt);
    if((capabilities & capability_resume) != 0)
    {
      set_token(make_token());
    }
  }
  capabilities_ = capabilities;
  negotiate(hello.max_frame, hello.max_message, hello.keepalive_ms);
  grace_ = config_.grace;
  control_.emplace_back(
    hello_ack_frame{
      .version = protocol_version,
      .capabilities = capabilities_,
      .token = token_,
      .rx_frames = rx_frames_,
      .resumed = resumed,
      .max_frame = static_cast<std::uint16_t>(config_.max_frame),
      .max_message = static_cast<std::uint32_t>(config_.max_message),
      .keepalive_ms = to_ms_field(config_.keepalive),
      .grace_ms = to_ms_field(grace_)});
  become_connected(resumed);
}

///
///
auto com_session::accept_hello_ack(const hello_ack_frame& ack) -> void
{
  if(ack.version != protocol_version || ack.max_frame < min_frame_size_limit)
  {
    fail_handshake("malformed HELLO_ACK");
    return;
  }
  const auto capabilities = ack.capabilities & our_capabilities();
  const auto resumed = resuming_ && ack.resumed && ack.token == token_;
  if(resumed)
  {
    if(!adopt_peer_rx(ack.rx_frames))
    {
      resuming_ = false;
      fail(close_reason::protocol_error, "the host holds frames that were never sent");
      return;
    }
  }
  else
  {
    reset_session(established_ ? std::optional{drop_reason::session_reset} : std::nullopt);
    set_token(ack.token);
  }
  capabilities_ = capabilities;
  negotiate(ack.max_frame, ack.max_message, ack.keepalive_ms);
  grace_ = std::chrono::milliseconds{ack.grace_ms};
  become_connected(resumed);
}

///
///
auto com_session::handle_control(const frame_header& header, const std::span<const std::byte> payload) -> void
{
  const auto type = static_cast<control_type>(header.id);
  if(type == control_type::hello || type == control_type::hello_ack)
  {
    fail(close_reason::protocol_error, "handshake frame in an established session");
    return;
  }
  if(header.seq != low16(rx_frames_))
  {
    fail(close_reason::protocol_error, "control frame out of sequence");
    return;
  }
  switch(type)
  {
  case control_type::ack:
    if(const auto frame = parse_ack(payload))
    {
      on_ack(frame->rx_frames);
      return;
    }
    break;
  case control_type::ping:
    if(const auto frame = parse_ping(payload))
    {
      control_.emplace_back(pong_frame{.nonce = frame->nonce, .time_us = system_time_us()});
      return;
    }
    break;
  case control_type::pong:
    if(const auto frame = parse_pong(payload))
    {
      on_pong(*frame);
      return;
    }
    break;
  case control_type::close:
    if(const auto frame = parse_close(payload))
    {
      finish_close(peer_close(*frame));
      return;
    }
    break;
  case control_type::error:
    if(const auto frame = parse_error(payload))
    {
      on_peer_error(*frame);
      return;
    }
    break;
  default:
    // A control frame from a later version or capability.
    return;
  }
  fail(close_reason::protocol_error, "control frame too short");
}

///
///
auto com_session::handle_data(const frame_header& header, const std::span<const std::byte> payload) -> void
{
  if(header.seq != low16(rx_frames_))
  {
    fail(close_reason::protocol_error, "DATA frame out of sequence");
    return;
  }
  if(header.compressed)
  {
    fail(close_reason::protocol_error, "compressed frame without the capability");
    return;
  }
  auto& r = reassembly_.at(header.channel);
  auto data = payload;
  if(!r.active)
  {
    r = reassembly{.active = true, .id = header.id};
    if(header.ttl)
    {
      if(data.size() < ttl_field_size)
      {
        fail(close_reason::protocol_error, "frame too short for its deadline");
        return;
      }
      r.deadline = clock_t::now() + std::chrono::milliseconds{decode_u32(data.first<ttl_field_size>())};
      data = data.subspan(ttl_field_size);
    }
  }
  else
  {
    if(header.ttl || header.id != r.id)
    {
      fail(close_reason::protocol_error, "continuation frame does not match its message");
      return;
    }
    if(header.last && header.length == header_size)
    {
      r = reassembly{};
      count_rx_frame(header.length);
      return;
    }
  }
  auto trailer = std::span<const std::byte>{};
  if(header.last && (capabilities_ & capability_body_crc) != 0)
  {
    if(data.size() < crc_trailer_size)
    {
      fail(close_reason::protocol_error, "frame too short for its CRC");
      return;
    }
    trailer = data.last(crc_trailer_size);
    data = data.first(data.size() - crc_trailer_size);
  }
  if(r.body.size() + data.size() > config_.max_message)
  {
    fail(close_reason::message_too_large, std::format("message {} exceeds {} bytes", r.id, config_.max_message));
    return;
  }
  r.body.insert(r.body.end(), data.begin(), data.end());
  r.crc.update(data);
  count_rx_frame(header.length);
  if(!header.last)
  {
    return;
  }
  if(!trailer.empty() && r.crc.value() != decode_u32(trailer.first<crc_trailer_size>()))
  {
    fail(close_reason::protocol_error, "message body CRC mismatch");
    return;
  }
  {
    const auto lock = std::scoped_lock{stats_mutex_};
    ++stats_.messages_received;
  }
  auto finished = std::exchange(r, reassembly{});
  if(finished.deadline && clock_t::now() >= *finished.deadline)
  {
    control_.emplace_back(error_frame{.code = error_expired, .channel = header.channel, .id = finished.id});
    emit_dropped(header.channel, finished.id, drop_reason::expired_on_arrival);
    return;
  }
  deliver(header.channel, finished.id, std::move(finished.body));
}

///
///
auto com_session::count_rx_frame(const std::size_t bytes) -> void
{
  ++rx_frames_;
  ++rx_unacked_frames_;
  rx_unacked_bytes_ += bytes;
  if(rx_unacked_frames_ >= ack_frame_threshold || rx_unacked_bytes_ >= ack_byte_threshold)
  {
    ack_due_ = true;
  }
  else
  {
    arm_ack_timer();
  }
}

///
///
auto com_session::on_ack(const std::uint32_t peer_rx) -> void
{
  if(!serial_after(peer_rx, tx_acked_))
  {
    return;
  }
  if(serial_after(peer_rx, next_write_frame_))
  {
    fail(close_reason::protocol_error, "acknowledgement of frames never sent");
    return;
  }
  while(tx_acked_ != peer_rx)
  {
    unacked_bytes_ -= replay_.front().wire_size;
    replay_.pop_front();
    ++tx_acked_;
  }
  check_flush_complete();
  pump_tx();
}

///
///
auto com_session::on_pong(const pong_frame& pong) -> void
{
  if(pong.nonce == ping_nonce_)
  {
    const auto round_trip = std::chrono::duration_cast<std::chrono::microseconds>(clock_t::now() - ping_sent_);
    const auto local_midpoint = static_cast<std::int64_t>(ping_sent_us_) + (round_trip.count() / 2);
    const auto lock = std::scoped_lock{stats_mutex_};
    stats_.round_trip = round_trip;
    stats_.clock_offset = std::chrono::microseconds{static_cast<std::int64_t>(pong.time_us) - local_midpoint};
  }
  on_ack(pong.rx_frames);
}

///
///
auto com_session::on_peer_error(const error_frame& error) -> void
{
  if(error.code == error_unknown_id)
  {
    emit_dropped(error.channel, error.id, drop_reason::peer_no_handler);
  }
  else if(error.code == error_expired)
  {
    emit_dropped(error.channel, error.id, drop_reason::peer_expired);
  }
}

// ---- Sending ----

// The call chains clang-tidy reports as recursion here run through completion
// handlers: pump_tx() starts a write whose handler calls pump_tx() again, but
// only once the write completes, from the executor, never inside the call.
// NOLINTBEGIN(misc-no-recursion)

///
///
auto com_session::wake_tx() -> void
{
  if(!tx_wake_posted_.exchange(true))
  {
    asio::post(
      strand_,
      [self = shared_from_this()] -> void
      {
        self->tx_wake_posted_ = false;
        self->pump_tx();
      });
  }
}

///
///
auto com_session::pump_tx() -> void
{
  const auto current = state_.load();
  if(writing_ ||
     !io_ ||
     (current != com_state::handshaking && current != com_state::connected && current != com_state::closing))
  {
    return;
  }
  const auto batch = std::make_shared<write_batch>();
  while(!control_.empty())
  {
    append_control(*batch, std::move(control_.front()));
    control_.pop_front();
  }
  const auto established = current == com_state::connected || current == com_state::closing;
  if(established && !close_queued_)
  {
    append_data(*batch);
  }
  if(batch->buffers.empty() && flush_complete())
  {
    // The last of what a flushing close waited for was dropped rather than
    // sent, so no acknowledgement will come to end the flush. The CLOSE goes
    // out here rather than through queue_close(), which would call back in.
    flushing_ = false;
    close_queued_ = true;
    cancel_session_timer();
    append_control(
      *batch, close_frame{.reason = static_cast<std::uint8_t>(pending_close_.reason), .text = pending_close_.text});
  }
  if(established && rx_frames_ != acked_rx_ && (ack_due_ || !batch->buffers.empty()) && !batch->has_close)
  {
    batch->controls.push_back(encode_frame(ack_frame{.rx_frames = rx_frames_}, next_write_frame_));
    batch->buffers.emplace_back(asio::buffer(batch->controls.back()));
    acked_rx_ = rx_frames_;
  }
  if(acked_rx_ == rx_frames_)
  {
    ack_due_ = false;
    rx_unacked_frames_ = 0;
    rx_unacked_bytes_ = 0;
  }
  if(batch->buffers.empty())
  {
    return;
  }
  writing_ = true;
  last_tx_ = clock_t::now();
  asio::async_write(
    *io_,
    batch->buffers,
    asio::bind_executor(
      strand_,
      [self = shared_from_this(), link = link_, batch](const std::error_code ec, const std::size_t bytes) -> void
      { self->on_write(link, *batch, ec, bytes); }));
}

///
///
auto com_session::append_control(write_batch& batch, control_t control) -> void
{
  auto frame = std::visit(
    [this, &batch](auto& c) -> std::vector<std::byte>
    {
      using frame_t = std::remove_cvref_t<decltype(c)>;
      if constexpr(std::is_same_v<frame_t, hello_frame> || std::is_same_v<frame_t, hello_ack_frame>)
      {
        return encode_frame(c);
      }
      else
      {
        if constexpr(std::is_same_v<frame_t, pong_frame>)
        {
          c.rx_frames = rx_frames_;
          acked_rx_ = rx_frames_;
        }
        if constexpr(std::is_same_v<frame_t, close_frame>)
        {
          batch.has_close = true;
        }
        return encode_frame(c, next_write_frame_);
      }
    },
    control);
  batch.controls.push_back(std::move(frame));
  batch.buffers.emplace_back(asio::buffer(batch.controls.back()));
  batch.bytes += batch.controls.back().size();
}

///
///
auto com_session::append_data(write_batch& batch) -> void
{
  // Counted apart from the control frames already in the write, so that
  // those never keep a message from going out with them.
  auto gathered = std::size_t{0};
  while(batch.frames < max_frames_per_write && gathered < config_.max_write_bytes)
  {
    if(next_write_frame_ == tx_frames_ && !make_frame())
    {
      break;
    }
    const auto& frame = replay_.at(next_write_frame_ - tx_acked_);
    append_frame(batch, frame);
    if(serial_after(frames_ever_written_, next_write_frame_))
    {
      ++batch.frames_replayed;
    }
    else
    {
      frames_ever_written_ = next_write_frame_ + 1;
      if(frame.header.last)
      {
        ++batch.messages_completed;
      }
    }
    gathered += frame.wire_size;
    ++next_write_frame_;
    ++batch.frames;
  }
}

///
///
auto com_session::append_frame(write_batch& batch, const sent_frame& frame) -> void
{
  auto& prefix = batch.prefixes.emplace_back();
  const auto header = encode_header(frame.header);
  std::ranges::copy(header, prefix.begin());
  auto prefix_size = header_size;
  if(frame.header.ttl && frame.message->deadline)
  {
    // The time left now, rewritten every time the frame is written, so a
    // replay after a resume carries what is really left.
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(*frame.message->deadline - clock_t::now());
    std::ranges::copy(encode_u32(to_ms_field(left)), std::next(prefix.begin(), header_size));
    prefix_size += ttl_field_size;
  }
  batch.buffers.emplace_back(asio::buffer(prefix.data(), prefix_size));
  if(frame.length != 0)
  {
    batch.buffers.emplace_back(asio::buffer(std::span{frame.message->body}.subspan(frame.offset, frame.length)));
  }
  if(frame.trailer)
  {
    batch.buffers.emplace_back(asio::buffer(batch.trailers.emplace_back(encode_u32(frame.message->crc))));
  }
  batch.messages.push_back(frame.message);
  batch.bytes += frame.wire_size;
}

///
///
auto com_session::make_frame() -> bool
{
  if(unacked_bytes_ != 0 && unacked_bytes_ + tx_max_frame_ > config_.window)
  {
    return false;
  }
  for(auto channel = channel_t{0}; channel < channel_count; ++channel)
  {
    auto& message = current_.at(channel);
    if(!message)
    {
      message = take_next(channel);
    }
    if(!message)
    {
      continue;
    }
    const auto first = message->offset == 0;
    const auto ttl = first && message->deadline.has_value();
    const auto trailer_size = (capabilities_ & capability_body_crc) != 0 ? crc_trailer_size : std::size_t{0};
    const auto capacity = tx_max_frame_ - header_size - (ttl ? ttl_field_size : 0);
    const auto remaining = message->body.size() - message->offset;
    const auto last = remaining + trailer_size <= capacity;
    // Never an empty last frame: with no payload it would read as an abort.
    const auto length = last ? remaining : std::min(capacity, remaining - 1);
    auto frame = sent_frame{
      .message = message,
      .offset = message->offset,
      .length = length,
      .header =
        frame_header{
                     .control = false, .id = message->id, .last = last, .channel = channel, .ttl = ttl, .seq = low16(tx_frames_)},
      .trailer = last && trailer_size != 0
    };
    frame.wire_size = header_size + (ttl ? ttl_field_size : 0) + length + (frame.trailer ? trailer_size : 0);
    frame.header.length = static_cast<std::uint16_t>(frame.wire_size);
    message->offset += length;
    if(last)
    {
      message.reset();
    }
    unacked_bytes_ += frame.wire_size;
    replay_.push_back(std::move(frame));
    ++tx_frames_;
    return true;
  }
  return false;
}

///
///
auto com_session::take_next(const channel_t channel) -> out_sptr_t
{
  while(true)
  {
    auto message = out_sptr_t{};
    {
      const auto lock = std::scoped_lock{queue_mutex_};
      auto& queue = queued_.at(channel);
      if(queue.empty())
      {
        return nullptr;
      }
      message = std::move(queue.front());
      queue.pop_front();
      queued_bytes_.at(channel) -= message->body.size();
    }
    if(message->deadline && clock_t::now() >= *message->deadline)
    {
      emit_dropped(channel, message->id, drop_reason::expired);
      continue;
    }
    if(message->body.size() > peer_max_message_)
    {
      emit_dropped(channel, message->id, drop_reason::too_large);
      continue;
    }
    if((capabilities_ & capability_body_crc) != 0)
    {
      message->crc = crc32c::of(message->body);
    }
    return message;
  }
}

///
///
auto com_session::on_write(
  const std::uint64_t link, const write_batch& batch, const std::error_code ec, const std::size_t bytes) -> void
{
  if(link != link_)
  {
    return;
  }
  writing_ = false;
  if(ec)
  {
    on_link_failed(ec.message());
    return;
  }
  {
    const auto lock = std::scoped_lock{stats_mutex_};
    stats_.bytes_sent += bytes;
    stats_.messages_sent += batch.messages_completed;
    stats_.frames_replayed += batch.frames_replayed;
  }
  if(batch.has_close)
  {
    // Give the peer a moment to read the CLOSE and close its end; ending the
    // stream first could cost it the frame.
    arm_session_timer(clock_t::now() + config_.close_timeout, session_timer_purpose::linger);
    return;
  }
  pump_tx();
}

///
///
auto com_session::report_unknown(const channel_t channel, const message_id_t id) -> void
{
  if(state_.load() == com_state::connected)
  {
    control_.emplace_back(error_frame{.code = error_unknown_id, .channel = channel, .id = id});
    pump_tx();
  }
}

// NOLINTEND(misc-no-recursion)

// ---- Timers ----

///
///
auto com_session::arm_session_timer(const clock_t::time_point when, const session_timer_purpose purpose) -> void
{
  session_timer_purpose_ = purpose;
  const auto generation = ++session_timer_generation_;
  session_timer_.expires_at(when);
  session_timer_.async_wait(
    asio::bind_executor(
      strand_,
      [self = shared_from_this(), generation](const std::error_code ec) -> void
      { self->on_session_timer(generation, ec); }));
}

///
///
auto com_session::cancel_session_timer() -> void
{
  ++session_timer_generation_;
  session_timer_.cancel();
}

///
///
auto com_session::on_session_timer(const std::uint64_t generation, const std::error_code ec) -> void
{
  if(ec || generation != session_timer_generation_)
  {
    return;
  }
  switch(session_timer_purpose_)
  {
  case session_timer_purpose::handshake: fail_handshake("timed out"); break;
  case session_timer_purpose::grace:
    finish_close({.reason = close_reason::session_expired, .text = "not resumed within the grace period"});
    break;
  case session_timer_purpose::flush: queue_close(); break;
  case session_timer_purpose::linger: finish_close(pending_close_); break;
  }
}

///
///
auto com_session::arm_ack_timer() -> void
{
  if(ack_timer_armed_)
  {
    return;
  }
  ack_timer_armed_ = true;
  ack_timer_.expires_after(ack_delay);
  ack_timer_.async_wait(
    asio::bind_executor(
      strand_,
      [self = shared_from_this(), link = link_](const std::error_code ec) -> void
      {
        if(ec || link != self->link_)
        {
          return;
        }
        self->ack_timer_armed_ = false;
        self->ack_due_ = true;
        self->pump_tx();
      }));
}

///
///
auto com_session::arm_keepalive() -> void
{
  if(keepalive_.count() == 0)
  {
    return;
  }
  const auto next = std::min(last_tx_ + keepalive_, last_rx_ + (dead_after_intervals * keepalive_));
  keepalive_timer_.expires_at(std::max(next, clock_t::now() + std::chrono::milliseconds{1}));
  keepalive_timer_.async_wait(
    asio::bind_executor(
      strand_,
      [self = shared_from_this(), link = link_](const std::error_code ec) -> void { self->on_keepalive(link, ec); }));
}

///
///
auto com_session::on_keepalive(const std::uint64_t link, const std::error_code ec) -> void
{
  const auto current = state_.load();
  if(ec || link != link_ || (current != com_state::connected && current != com_state::closing))
  {
    return;
  }
  const auto now = clock_t::now();
  if(rx_paused_)
  {
    // Not reading is this side's own choice, not the peer's silence.
    last_rx_ = now;
  }
  if(now - last_rx_ >= dead_after_intervals * keepalive_)
  {
    on_link_failed("no keepalive from the peer");
    return;
  }
  if(writing_)
  {
    // A write in progress is this side transmitting, however long the
    // transport takes over it; counted from when it began, the next probe
    // would be overdue at once, and the timer would fire again and again.
    last_tx_ = now;
  }
  if(now - last_tx_ >= keepalive_)
  {
    ping_sent_ = now;
    ping_sent_us_ = system_time_us();
    control_.emplace_back(ping_frame{.nonce = ++ping_nonce_, .time_us = ping_sent_us_});
    pump_tx();
  }
  arm_keepalive();
}

// ---- Delivery ----

///
///
auto com_session::enqueue_event(std::function<void()> run, const std::size_t bytes) -> void
{
  {
    const auto lock = std::scoped_lock{event_mutex_};
    events_.push_back(event{.run = std::move(run), .bytes = bytes});
    pending_delivery_bytes_ += bytes;
    if(drain_posted_)
    {
      return;
    }
    drain_posted_ = true;
  }
  asio::post(handler_executor_, [self = shared_from_this()] -> void { self->drain(); });
}

///
///
auto com_session::drain() -> void
{
  for(auto count = 0; count < events_per_turn; ++count)
  {
    auto next = event{};
    {
      const auto lock = std::scoped_lock{event_mutex_};
      if(events_.empty())
      {
        drain_posted_ = false;
        return;
      }
      next = std::move(events_.front());
      events_.pop_front();
    }
    run_event(next.run);
    if(next.bytes != 0)
    {
      auto resume = false;
      {
        const auto lock = std::scoped_lock{event_mutex_};
        pending_delivery_bytes_ -= next.bytes;
        resume = rx_paused_ && pending_delivery_bytes_ <= config_.max_pending_delivery / 2;
      }
      if(resume)
      {
        asio::post(strand_, [self = shared_from_this()] -> void { self->resume_reading(); });
      }
    }
  }
  // Yield the handler executor to other work, and carry on afterwards.
  asio::post(handler_executor_, [self = shared_from_this()] -> void { self->drain(); });
}

///
///
auto com_session::run_event(const std::function<void()>& run) -> void
{
  gate_.run(run, "com_prot");
}

///
///
auto com_session::deliver(const channel_t channel, const message_id_t id, std::vector<std::byte> body) -> void
{
  const auto bytes = body.size();
  enqueue_event(
    [this, message = received_message{.channel = channel, .id = id, .body = std::move(body)}] mutable -> void
    { dispatch(std::move(message)); },
    bytes);
}

///
///
auto com_session::dispatch(received_message message) -> void
{
  auto handler = std::shared_ptr<com_prot::handler_t>{};
  {
    const auto lock = std::scoped_lock{handler_mutex_};
    const auto found = handlers_.find(message.id);
    if(found != handlers_.end())
    {
      handler = found->second;
    }
  }
  if(!handler)
  {
    signals_->on_message_dropped(
      dropped_message{.channel = message.channel, .id = message.id, .reason = drop_reason::no_handler});
    asio::post(
      strand_,
      [self = shared_from_this(), channel = message.channel, id = message.id] -> void
      { self->report_unknown(channel, id); });
    return;
  }
  (*handler)(std::move(message));
}

///
///
auto com_session::emit_dropped(const channel_t channel, const message_id_t id, const drop_reason reason) -> void
{
  enqueue_event(
    [this, dropped = dropped_message{.channel = channel, .id = id, .reason = reason}] -> void
    { signals_->on_message_dropped(dropped); });
}

} // namespace arude::net::detail

namespace arude::net
{

namespace
{

///
/// Throws unless an id fits in its 10 bits.
///
auto check_id(const message_id_t id, const std::source_location loc) -> void
{
  if(id > max_message_id)
  {
    throw exception<>{std::format("com_prot: message id {} is above {}", id, max_message_id), loc};
  }
}

///
/// Throws unless a channel exists.
///
auto check_channel(const channel_t channel, const std::source_location loc) -> void
{
  if(channel >= channel_count)
  {
    throw exception<>{std::format("com_prot: channel {} does not exist", static_cast<unsigned>(channel)), loc};
  }
}

} // namespace

///
///
com_prot::com_prot(const executor_t& io_executor, const com_prot_config& config)
  : com_prot{io_executor, io_executor, config}
{
}

///
///
com_prot::com_prot(const executor_t& io_executor, const executor_t& handler_executor, const com_prot_config& config)
  : session_{std::make_shared<detail::com_session>(io_executor, handler_executor, config, sigs())}
{
}

///
///
com_prot::~com_prot() noexcept
{
  try
  {
    session_->close(close_reason::going_away, false);
  }
  catch(...) // NOLINT(bugprone-empty-catch): a dtor has nowhere to report a failed allocation.
  {
  }
  session_->detach();
}

///
///
auto com_prot::connect(std::unique_ptr<com_io> io, const std::source_location loc) -> void
{
  session_->start(com_role::client, std::move(io), loc);
}

///
///
auto com_prot::host(std::unique_ptr<com_io> io, const std::source_location loc) -> void
{
  session_->start(com_role::host, std::move(io), loc);
}

///
///
auto com_prot::close(const close_reason reason, const close_mode mode) -> void
{
  session_->close(reason, mode == close_mode::flush);
}

///
///
auto com_prot::state() const -> com_state
{
  return session_->state();
}

///
///
auto com_prot::role() const -> com_role
{
  return session_->role();
}

///
///
auto com_prot::stats() const -> com_stats
{
  return session_->stats();
}

///
///
auto com_prot::adopt(
  std::unique_ptr<com_io> io, const detail::hello_frame& hello, const std::span<const std::byte> rest) -> void
{
  session_->adopt(std::move(io), hello, rest);
}

///
///
auto com_prot::holds_token(const std::span<const std::byte, 16> token) const -> bool
{
  return session_->holds_token(token);
}

///
///
auto com_prot::send_message(
  const message_id_t id, std::vector<std::byte> body, const send_options& options, const std::source_location loc)
  -> void
{
  check_id(id, loc);
  check_channel(options.channel, loc);
  session_->send(id, std::move(body), options);
}

///
///
auto com_prot::set_handler(const message_id_t id, handler_t handler, const std::source_location loc) -> void
{
  check_id(id, loc);
  session_->set_handler(id, std::move(handler));
}

///
///
auto com_prot::set_channel_config(const channel_t channel, const channel_config& config, const std::source_location loc)
  -> void
{
  check_channel(channel, loc);
  session_->set_channel_config(channel, config);
}

///
///
auto com_prot::queued_on(const channel_t channel, const std::source_location loc) const -> std::size_t
{
  check_channel(channel, loc);
  return session_->queued_bytes(channel);
}

} // namespace arude::net
