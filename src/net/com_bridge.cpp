///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::net::com_bridge, and the arude::net::detail::bridge_core behind it.
///

#include "arude/net/com_bridge.hpp"

#include "arude/exception.hpp"
#include "arude/net/com_io.hpp"
#include "arude/net/detail/callback_gate.hpp"
#include "arude/net/memory_io.hpp"

#include <asio/any_io_executor.hpp>
#include <asio/bind_executor.hpp>
#include <asio/buffer.hpp>
#include <asio/error.hpp>
#include <asio/post.hpp>
#include <asio/steady_timer.hpp>
#include <asio/strand.hpp>
#include <asio/write.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <random>
#include <source_location>
#include <span>
#include <system_error>
#include <utility>
#include <vector>

namespace arude::net::detail
{

namespace
{

///
/// Bytes read from an end at a time.
///
inline constexpr auto read_size = std::size_t{16} * 1024;

///
/// The clock the impairments are timed on, the one asio::steady_timer uses.
///
using steady_t = std::chrono::steady_clock;

///
/// Bytes on their way across, and when they arrive.
///
struct piece final
{
  std::vector<std::byte> bytes;
  steady_t::time_point due;
  // How many of them had a bit flipped, for the statistics.
  std::size_t corrupted = 0;
};

///
/// One direction: what it reads from, writes to, and holds in between.
///
struct lane final
{
  ///
  /// Makes an idle lane whose timer runs on the bridge's strand.
  ///
  explicit lane(const asio::strand<asio::any_io_executor>& strand);

  com_io* source = nullptr;
  com_io* destination = nullptr;
  link_impairment impairment;
  bridge_flow flow = bridge_flow::pass;
  std::deque<piece> queue;
  std::size_t queued = 0;
  bool reading = false;
  bool writing = false;
  bool waiting = false;
  // The source ended its stream or failed; what is queued still goes out.
  bool source_ended = false;
  std::error_code end;
  // When the simulated line is free to carry the next byte.
  steady_t::time_point line_free;
  // When the last piece arrives, which no later piece may precede.
  steady_t::time_point last_due;
  // Bytes until the next bit error, once drawn.
  std::uint64_t until_error = 0;
  bool error_drawn = false;
  std::vector<std::byte> buffer = std::vector<std::byte>(read_size);
  asio::steady_timer timer;
};

///
///
lane::lane(const asio::strand<asio::any_io_executor>& strand)
  : timer{strand}
{
}

} // namespace

///
/// The bridge's state, on a strand. Statistics are read from any thread, so
/// they have a mutex of their own.
///
class bridge_core final : public std::enable_shared_from_this<bridge_core>
{
public: // Structors
  ///
  /// Takes the ends; nothing moves until start().
  /// \param executor Executor to make the strand over.
  /// \param first The first end.
  /// \param second The second end.
  /// \param config Impairments and limits.
  /// \param signals The owner's signals, emitted through the gate.
  ///
  bridge_core(
    const asio::any_io_executor& executor,
    std::unique_ptr<com_io> first,
    std::unique_ptr<com_io> second,
    const com_bridge_config& config,
    com_bridge_signals& signals);

public: // Methods
  ///
  /// \see com_bridge::start
  ///
  auto start() -> void;

  ///
  /// \see com_bridge::impairment
  ///
  auto impairment(bridge_direction direction, const link_impairment& impairment) -> void;

  ///
  /// \see com_bridge::flow
  ///
  auto flow(bridge_direction direction, bridge_flow flow) -> void;

  ///
  /// \see com_bridge::close
  ///
  auto close() -> void;

  ///
  /// \see com_bridge::stats
  ///
  [[nodiscard]] auto stats(bridge_direction direction) const -> bridge_stats;

  ///
  /// Lets go of the owner: no signal runs after this returns.
  ///
  auto detach() noexcept -> void;

private: // Methods
  ///
  /// Reads from a lane's source, unless it is reading, ended or full.
  ///
  auto pump_read(std::size_t index) -> void;

  ///
  /// Takes what a read brought.
  ///
  auto on_read(std::size_t index, std::error_code ec, std::size_t bytes) -> void;

  ///
  /// Queues bytes read, cut into pieces, impaired and timed.
  ///
  auto admit(std::size_t index, std::span<const std::byte> bytes) -> void;

  ///
  /// Flips a bit in bytes, as the lane's error rate draws them.
  /// \return How many bytes were corrupted.
  ///
  auto corrupt(lane& l, std::span<std::byte> bytes) -> std::size_t;

  ///
  /// Writes a lane's next piece once it is due, unless the lane is busy or held.
  ///
  auto pump_write(std::size_t index) -> void;

  ///
  /// Takes the end of a write.
  ///
  auto on_written(std::size_t index, std::error_code ec) -> void;

  ///
  /// Discards what a lane holds but the piece being written.
  ///
  auto discard(std::size_t index) -> void;

  ///
  /// Closes both ends and reports why, once.
  ///
  auto shut(std::error_code ec) -> void;

private: // Variables
  asio::strand<asio::any_io_executor> strand_;
  std::array<std::unique_ptr<com_io>, 2> ends_;
  std::array<lane, 2> lanes_;
  std::size_t max_in_flight_ = 0;
  std::mt19937_64 random_;
  bool started_ = false;
  bool closed_ = false;
  mutable std::mutex stats_mutex_;
  std::array<bridge_stats, 2> stats_{};
  com_bridge_signals* signals_ = nullptr;
  callback_gate gate_;
};

///
///
bridge_core::bridge_core(
  const asio::any_io_executor& executor,
  std::unique_ptr<com_io> first,
  std::unique_ptr<com_io> second,
  const com_bridge_config& config,
  com_bridge_signals& signals)
  : strand_{asio::make_strand(executor)}
  , ends_{std::move(first), std::move(second)}
  , lanes_{lane{strand_}, lane{strand_}}
  , max_in_flight_{std::max(config.max_in_flight, std::size_t{1})}
  , random_{config.seed}
  , signals_{&signals}
{
  lanes_[0].source = ends_[0].get();
  lanes_[0].destination = ends_[1].get();
  lanes_[0].impairment = config.first_to_second;
  lanes_[1].source = ends_[1].get();
  lanes_[1].destination = ends_[0].get();
  lanes_[1].impairment = config.second_to_first;
}

///
///
auto bridge_core::start() -> void
{
  asio::post(
    strand_,
    [self = shared_from_this()] -> void
    {
      if(self->started_ || self->closed_)
      {
        return;
      }
      self->started_ = true;
      self->pump_read(0);
      self->pump_read(1);
    });
}

///
///
auto bridge_core::impairment(const bridge_direction direction, const link_impairment& impairment) -> void
{
  asio::post(
    strand_,
    [self = shared_from_this(), index = static_cast<std::size_t>(direction), impairment] -> void
    {
      auto& l = self->lanes_.at(index);
      l.impairment = impairment;
      l.error_drawn = false;
    });
}

///
///
auto bridge_core::flow(const bridge_direction direction, const bridge_flow flow) -> void
{
  asio::post(
    strand_,
    [self = shared_from_this(), index = static_cast<std::size_t>(direction), flow] -> void
    {
      self->lanes_.at(index).flow = flow;
      if(flow == bridge_flow::drop)
      {
        self->discard(index);
      }
      self->pump_write(index);
      self->pump_read(index);
    });
}

///
///
auto bridge_core::close() -> void
{
  asio::post(strand_, [self = shared_from_this()] -> void { self->shut(asio::error::operation_aborted); });
}

///
///
auto bridge_core::stats(const bridge_direction direction) const -> bridge_stats
{
  const auto lock = std::scoped_lock{stats_mutex_};
  return stats_.at(static_cast<std::size_t>(direction));
}

///
///
auto bridge_core::detach() noexcept -> void
{
  gate_.close();
}

///
///
auto bridge_core::pump_read(const std::size_t index) -> void
{
  auto& l = lanes_.at(index);
  if(closed_ || !started_ || l.reading || l.source_ended || l.queued >= max_in_flight_)
  {
    return;
  }
  l.reading = true;
  l.source->async_read_some(
    asio::buffer(l.buffer),
    asio::bind_executor(
      strand_,
      [self = shared_from_this(), index](const std::error_code ec, const std::size_t bytes) -> void
      { self->on_read(index, ec, bytes); }));
}

///
///
auto bridge_core::on_read(const std::size_t index, const std::error_code ec, const std::size_t bytes) -> void
{
  auto& l = lanes_.at(index);
  l.reading = false;
  if(closed_)
  {
    return;
  }
  admit(index, std::span{l.buffer}.first(bytes));
  if(ec)
  {
    l.source_ended = true;
    l.end = ec;
  }
  pump_write(index);
  pump_read(index);
}

///
///
auto bridge_core::admit(const std::size_t index, const std::span<const std::byte> bytes) -> void
{
  if(bytes.empty())
  {
    return;
  }
  auto& l = lanes_.at(index);
  if(l.flow == bridge_flow::drop)
  {
    const auto lock = std::scoped_lock{stats_mutex_};
    stats_.at(index).bytes_dropped += bytes.size();
    return;
  }
  const auto& impairment = l.impairment;
  const auto chunk = impairment.max_chunk == 0 ? bytes.size() : impairment.max_chunk;
  const auto now = steady_t::now();
  for(auto offset = std::size_t{0}; offset < bytes.size(); offset += chunk)
  {
    const auto part = bytes.subspan(offset, std::min(chunk, bytes.size() - offset));
    auto p = piece{
      .bytes = {part.begin(), part.end()}
    };
    p.corrupted = corrupt(l, p.bytes);
    // The line carries one byte after another: a piece starts once the line
    // is free, takes as long as its bytes need at the line's rate, and then
    // travels for the latency.
    const auto start = std::max(now, l.line_free);
    const auto carry = impairment.bytes_per_second == 0
                         ? steady_t::duration{0}
                         : std::chrono::duration_cast<steady_t::duration>(std::chrono::nanoseconds{
                             static_cast<std::int64_t>(part.size() * 1'000'000'000ULL / impairment.bytes_per_second)});
    l.line_free = start + carry;
    auto jitter = std::chrono::microseconds{0};
    if(impairment.jitter.count() > 0)
    {
      jitter = std::chrono::microseconds{
        std::uniform_int_distribution<std::int64_t>{0, impairment.jitter.count()}
        (random_)
      };
    }
    p.due = std::max(l.line_free + impairment.latency + jitter, l.last_due);
    l.last_due = p.due;
    l.queued += part.size();
    l.queue.push_back(std::move(p));
  }
  const auto lock = std::scoped_lock{stats_mutex_};
  stats_.at(index).bytes_in_flight = l.queued;
}

///
///
auto bridge_core::corrupt(lane& l, const std::span<std::byte> bytes) -> std::size_t
{
  const auto rate = std::clamp(l.impairment.byte_error_rate, 0.0, 1.0);
  if(rate <= 0.0)
  {
    return 0;
  }
  auto corrupted = std::size_t{0};
  auto position = std::size_t{0};
  while(position < bytes.size())
  {
    if(!l.error_drawn)
    {
      // The gap between errors, drawn once per error rather than a draw per byte.
      l.until_error = rate >= 1.0 ? 0 : std::geometric_distribution<std::uint64_t>{rate}(random_);
      l.error_drawn = true;
    }
    const auto left = bytes.size() - position;
    if(l.until_error >= left)
    {
      l.until_error -= left;
      break;
    }
    position += static_cast<std::size_t>(l.until_error);
    const auto bit = std::uniform_int_distribution<unsigned>{0, 7}(random_);
    bytes[position] ^= static_cast<std::byte>(1U << bit);
    ++corrupted;
    ++position;
    l.error_drawn = false;
  }
  return corrupted;
}

// The analyser sees pump_write() and on_written() call each other, but every
// call between them goes through an asynchronous operation, which never
// completes from inside the call that starts it.
// NOLINTBEGIN(misc-no-recursion)

///
///
auto bridge_core::pump_write(const std::size_t index) -> void
{
  auto& l = lanes_.at(index);
  if(closed_ || l.writing || l.waiting)
  {
    return;
  }
  if(l.queue.empty())
  {
    if(l.source_ended)
    {
      shut(l.end);
    }
    return;
  }
  if(l.flow == bridge_flow::hold)
  {
    return;
  }
  const auto& next = l.queue.front();
  if(next.due > steady_t::now())
  {
    l.waiting = true;
    l.timer.expires_at(next.due);
    l.timer.async_wait(
      asio::bind_executor(
        strand_,
        [self = shared_from_this(), index]([[maybe_unused]] const std::error_code ec) -> void
        {
          self->lanes_.at(index).waiting = false;
          self->pump_write(index);
        }));
    return;
  }
  l.writing = true;
  const auto direction = static_cast<bridge_direction>(index);
  gate_.run([this, direction, &next] -> void { signals_->on_data(direction, next.bytes); }, "com_bridge");
  asio::async_write(
    *l.destination,
    asio::buffer(next.bytes),
    asio::bind_executor(
      strand_,
      [self = shared_from_this(), index](const std::error_code ec, [[maybe_unused]] const std::size_t bytes) -> void
      { self->on_written(index, ec); }));
}

///
///
auto bridge_core::on_written(const std::size_t index, const std::error_code ec) -> void
{
  auto& l = lanes_.at(index);
  l.writing = false;
  if(closed_)
  {
    return;
  }
  if(ec)
  {
    shut(ec);
    return;
  }
  const auto& done = l.queue.front();
  l.queued -= done.bytes.size();
  {
    const auto lock = std::scoped_lock{stats_mutex_};
    auto& stats = stats_.at(index);
    stats.bytes_forwarded += done.bytes.size();
    stats.bytes_corrupted += done.corrupted;
    stats.bytes_in_flight = l.queued;
  }
  l.queue.pop_front();
  pump_write(index);
  pump_read(index);
}

// NOLINTEND(misc-no-recursion)

///
///
auto bridge_core::discard(const std::size_t index) -> void
{
  auto& l = lanes_.at(index);
  // The piece being written is the writer's until it completes.
  const auto keep = l.writing ? std::size_t{1} : std::size_t{0};
  auto dropped = std::size_t{0};
  while(l.queue.size() > keep)
  {
    dropped += l.queue.back().bytes.size();
    l.queue.pop_back();
  }
  l.queued -= dropped;
  // What was discarded no longer takes its time on the line, so what comes
  // next neither waits for it nor for the timer of a piece that is gone.
  l.line_free = {};
  l.last_due = {};
  l.timer.cancel();
  const auto lock = std::scoped_lock{stats_mutex_};
  auto& stats = stats_.at(index);
  stats.bytes_dropped += dropped;
  stats.bytes_in_flight = l.queued;
}

///
///
auto bridge_core::shut(const std::error_code ec) -> void
{
  if(closed_)
  {
    return;
  }
  closed_ = true;
  for(auto& l : lanes_)
  {
    l.timer.cancel();
    l.queue.clear();
    l.queued = 0;
  }
  for(const auto& end : ends_)
  {
    end->close();
  }
  {
    const auto lock = std::scoped_lock{stats_mutex_};
    for(auto& stats : stats_)
    {
      stats.bytes_in_flight = 0;
    }
  }
  gate_.run([this, ec] -> void { signals_->on_closed(ec); }, "com_bridge");
}

} // namespace arude::net::detail

namespace arude::net
{

///
///
com_bridge::com_bridge(
  const executor_t& executor,
  std::unique_ptr<com_io> first,
  std::unique_ptr<com_io> second,
  const com_bridge_config& config,
  const std::source_location loc)
{
  if(!first || !second)
  {
    throw exception<>{"com_bridge: an end is null", loc};
  }
  core_ = std::make_shared<detail::bridge_core>(executor, std::move(first), std::move(second), config, sigs());
}

///
///
com_bridge::~com_bridge() noexcept
{
  try
  {
    core_->close();
  }
  catch(...) // NOLINT(bugprone-empty-catch): only a failed allocation can throw here; the ends close with the core.
  {
  }
  core_->detach();
}

///
///
auto com_bridge::make_pair(const executor_t& executor, const com_bridge_config& config, const std::size_t capacity)
  -> bridged_pair
{
  auto [first, first_inner] = memory_io::make_pair(executor, capacity);
  auto [second_inner, second] = memory_io::make_pair(executor, capacity);
  auto bridge = std::make_unique<com_bridge>(executor, std::move(first_inner), std::move(second_inner), config);
  bridge->start();
  return bridged_pair{.first = std::move(first), .second = std::move(second), .bridge = std::move(bridge)};
}

///
///
auto com_bridge::start() -> void
{
  core_->start();
}

///
///
auto com_bridge::impairment(const bridge_direction direction, const link_impairment& impairment) -> void
{
  core_->impairment(direction, impairment);
}

///
///
auto com_bridge::flow(const bridge_direction direction, const bridge_flow flow) -> void
{
  core_->flow(direction, flow);
}

///
///
auto com_bridge::close() -> void
{
  core_->close();
}

///
///
auto com_bridge::stats(const bridge_direction direction) const -> bridge_stats
{
  return core_->stats(direction);
}

} // namespace arude::net
