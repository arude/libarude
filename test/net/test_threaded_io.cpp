///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// threaded_io over a simulated blocking device: both halves, read chunks and
/// gathered writes, cancelling and closing with the device mid-call, errors,
/// a context shutting down under it, and com_prot running over two of them.
///

#include "arude/exception.hpp"
#include "arude/log.hpp"
#include "arude/log_config.hpp"
#include "arude/net/blocking_device.hpp"
#include "arude/net/com_io.hpp"
#include "arude/net/com_prot.hpp"
#include "arude/net/com_prot_types.hpp"
#include "arude/net/threaded_io.hpp"
#include "test/net/com_prot_harness.hpp"

#include <asio/bind_cancellation_slot.hpp>
#include <asio/buffer.hpp>
#include <asio/cancellation_signal.hpp>
#include <asio/cancellation_type.hpp>
#include <asio/error.hpp>
#include <asio/io_context.hpp>
#include <asio/read.hpp>
#include <asio/write.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace
{

using namespace std::chrono_literals;
using com_prot_test::run_until;

///
/// How the simulated device behaves.
///
struct fake_options final
{
  std::chrono::milliseconds poll = 20ms;
  bool interruptible = true;
  std::size_t granularity = 1;
  // Most bytes one write takes; 0 for no limit.
  std::size_t max_write = 0;
  // Bytes each direction holds before a write has to wait.
  std::size_t capacity = std::size_t{1} << 20U;
};

///
/// What one side's device was asked to do.
///
struct fake_stats final
{
  std::size_t reads = 0;
  std::size_t largest_read = 0;
  std::vector<std::size_t> writes;
  std::size_t interrupts = 0;
  std::size_t closes = 0;
  bool closed_during_call = false;
};

///
/// The wire between two simulated devices: side s reads pipes_[s] and writes
/// pipes_[1 - s]. A test plays side 1 by hand through feed() and take().
///
class fake_wire final
{
public: // Structors
  explicit fake_wire(fake_options options);

public: // Methods
  ///
  /// Gives a side bytes to read.
  ///
  auto feed(std::size_t side, std::string_view text) -> void;

  ///
  /// Takes what a side wrote, waiting until there are at least some bytes.
  ///
  auto take(std::size_t side, std::size_t at_least = 1) -> std::string;

  ///
  /// Ends what a side reads, after the bytes it has.
  ///
  auto hang_up(std::size_t side) -> void;

  ///
  /// Breaks the wire: every call fails with connection_reset.
  ///
  auto sever() -> void;

  ///
  /// Makes every read, write, interrupt and close throw.
  ///
  auto throw_on_calls() -> void;

  ///
  /// Waits until a side's device is inside a number of calls at once.
  ///
  auto wait_in_call(std::size_t side, int calls = 1) -> bool;

  [[nodiscard]] auto stats(std::size_t side) -> fake_stats;

  // The device's own calls, on behalf of a side.
  auto read(std::size_t side, std::span<std::byte> buffer, std::error_code& ec) -> std::size_t;
  auto write(std::size_t side, std::span<const std::byte> buffer, std::error_code& ec) -> std::size_t;
  auto interrupt(std::size_t side) -> void;
  auto close(std::size_t side) -> void;

private: // Methods
  ///
  /// Counts a call in for as long as it lasts.
  ///
  auto enter(std::size_t side) -> std::shared_ptr<void>;

private: // Variables
  fake_options options_;
  std::mutex mutex_;
  std::condition_variable changed_;
  std::array<std::deque<std::byte>, 2> pipes_;
  std::array<bool, 2> ended_{};
  std::array<std::uint64_t, 2> interrupts_{};
  std::array<int, 2> in_call_{};
  std::array<fake_stats, 2> stats_;
  bool severed_ = false;
  bool throw_on_calls_ = false;
};

///
/// One side of a fake_wire, as a blocking_device.
///
class fake_device final : public arude::net::blocking_device
{
public: // Structors
  fake_device(std::shared_ptr<fake_wire> wire, std::size_t side, std::size_t granularity);

private: // Overrides
  [[nodiscard]] auto do_description() const -> std::string override;
  [[nodiscard]] auto do_read_granularity() const -> std::size_t override;
  auto do_read_some(std::span<std::byte> buffer, std::error_code& ec) -> std::size_t override;
  auto do_write_some(std::span<const std::byte> buffer, std::error_code& ec) -> std::size_t override;
  auto do_interrupt() -> void override;
  auto do_close() -> void override;

private: // Variables
  std::shared_ptr<fake_wire> wire_;
  std::size_t side_ = 0;
  std::size_t granularity_ = 1;
};

///
///
fake_wire::fake_wire(const fake_options options)
  : options_{options}
{
}

///
///
auto fake_wire::feed(const std::size_t side, const std::string_view text) -> void
{
  const auto lock = std::scoped_lock{mutex_};
  for(const auto c : text)
  {
    pipes_.at(side).push_back(static_cast<std::byte>(c));
  }
  changed_.notify_all();
}

///
///
auto fake_wire::take(const std::size_t side, const std::size_t at_least) -> std::string
{
  auto lock = std::unique_lock{mutex_};
  auto& pipe = pipes_.at(1 - side);
  changed_.wait_for(lock, 5s, [&pipe, at_least] -> bool { return pipe.size() >= at_least; });
  auto text = std::string{};
  for(const auto b : pipe)
  {
    text.push_back(static_cast<char>(b));
  }
  pipe.clear();
  changed_.notify_all();
  return text;
}

///
///
auto fake_wire::hang_up(const std::size_t side) -> void
{
  const auto lock = std::scoped_lock{mutex_};
  ended_.at(side) = true;
  changed_.notify_all();
}

///
///
auto fake_wire::sever() -> void
{
  const auto lock = std::scoped_lock{mutex_};
  severed_ = true;
  changed_.notify_all();
}

///
///
auto fake_wire::throw_on_calls() -> void
{
  const auto lock = std::scoped_lock{mutex_};
  throw_on_calls_ = true;
  changed_.notify_all();
}

///
///
auto fake_wire::wait_in_call(const std::size_t side, const int calls) -> bool
{
  auto lock = std::unique_lock{mutex_};
  return changed_.wait_for(lock, 5s, [this, side, calls] -> bool { return in_call_.at(side) >= calls; });
}

///
///
auto fake_wire::stats(const std::size_t side) -> fake_stats
{
  const auto lock = std::scoped_lock{mutex_};
  return stats_.at(side);
}

///
///
auto fake_wire::enter(const std::size_t side) -> std::shared_ptr<void>
{
  ++in_call_.at(side);
  changed_.notify_all();
  // Released with the lock held, as every call returns under it.
  return {nullptr, [this, side](void*) -> void { --in_call_.at(side); }};
}

///
///
auto fake_wire::read(const std::size_t side, const std::span<std::byte> buffer, std::error_code& ec) -> std::size_t
{
  auto lock = std::unique_lock{mutex_};
  const auto call = enter(side);
  auto& stats = stats_.at(side);
  ++stats.reads;
  stats.largest_read = std::max(stats.largest_read, buffer.size());
  if(throw_on_calls_)
  {
    throw std::runtime_error{"the device failed"};
  }
  auto& pipe = pipes_.at(side);
  const auto generation = interrupts_.at(side);
  changed_.wait_for(
    lock,
    options_.poll,
    [&] -> bool
    {
      return severed_ ||
             !pipe.empty() ||
             ended_.at(side) ||
             (options_.interruptible && interrupts_.at(side) != generation);
    });
  if(severed_)
  {
    ec = asio::error::connection_reset;
    return 0;
  }
  if(!pipe.empty())
  {
    const auto bytes = std::min(buffer.size(), pipe.size());
    std::copy_n(pipe.begin(), bytes, buffer.begin());
    pipe.erase(pipe.begin(), std::next(pipe.begin(), static_cast<std::ptrdiff_t>(bytes)));
    changed_.notify_all();
    return bytes;
  }
  if(ended_.at(side))
  {
    ec = asio::error::eof;
  }
  return 0;
}

///
///
auto fake_wire::write(const std::size_t side, const std::span<const std::byte> buffer, std::error_code& ec)
  -> std::size_t
{
  auto lock = std::unique_lock{mutex_};
  const auto call = enter(side);
  if(throw_on_calls_)
  {
    throw std::runtime_error{"the device failed"};
  }
  auto& pipe = pipes_.at(1 - side);
  const auto generation = interrupts_.at(side);
  changed_.wait_for(
    lock,
    options_.poll,
    [&] -> bool
    {
      return severed_ ||
             pipe.size() < options_.capacity ||
             (options_.interruptible && interrupts_.at(side) != generation);
    });
  if(severed_)
  {
    ec = asio::error::connection_reset;
    return 0;
  }
  auto bytes = std::min(buffer.size(), options_.capacity - std::min(options_.capacity, pipe.size()));
  if(options_.max_write != 0)
  {
    bytes = std::min(bytes, options_.max_write);
  }
  if(bytes != 0)
  {
    pipe.insert(pipe.end(), buffer.begin(), std::next(buffer.begin(), static_cast<std::ptrdiff_t>(bytes)));
    stats_.at(side).writes.push_back(bytes);
    changed_.notify_all();
  }
  return bytes;
}

///
///
auto fake_wire::interrupt(const std::size_t side) -> void
{
  const auto lock = std::scoped_lock{mutex_};
  ++interrupts_.at(side);
  ++stats_.at(side).interrupts;
  changed_.notify_all();
  if(throw_on_calls_)
  {
    throw std::runtime_error{"the device failed"};
  }
}

///
///
auto fake_wire::close(const std::size_t side) -> void
{
  const auto lock = std::scoped_lock{mutex_};
  auto& stats = stats_.at(side);
  ++stats.closes;
  stats.closed_during_call = stats.closed_during_call || in_call_.at(side) != 0;
  ended_.at(1 - side) = true;
  changed_.notify_all();
  if(throw_on_calls_)
  {
    throw std::runtime_error{"the device failed"};
  }
}

///
///
fake_device::fake_device(std::shared_ptr<fake_wire> wire, const std::size_t side, const std::size_t granularity)
  : wire_{std::move(wire)}
  , side_{side}
  , granularity_{granularity}
{
}

///
///
auto fake_device::do_description() const -> std::string
{
  return "fake " + std::to_string(side_);
}

///
///
auto fake_device::do_read_granularity() const -> std::size_t
{
  return granularity_;
}

///
///
auto fake_device::do_read_some(const std::span<std::byte> buffer, std::error_code& ec) -> std::size_t
{
  return wire_->read(side_, buffer, ec);
}

///
///
auto fake_device::do_write_some(const std::span<const std::byte> buffer, std::error_code& ec) -> std::size_t
{
  return wire_->write(side_, buffer, ec);
}

///
///
auto fake_device::do_interrupt() -> void
{
  wire_->interrupt(side_);
}

///
///
auto fake_device::do_close() -> void
{
  wire_->close(side_);
}

///
/// A device that reads nothing and has none of the optional calls.
///
class bare_device final : public arude::net::blocking_device
{
private: // Overrides
  [[nodiscard]] auto do_description() const -> std::string override { return {}; }
  auto do_read_some(std::span<std::byte> buffer, std::error_code& ec) -> std::size_t override;
  auto do_write_some(std::span<const std::byte> buffer, std::error_code& ec) -> std::size_t override;
  auto do_close() -> void override {}
};

///
///
auto bare_device::do_read_some([[maybe_unused]] const std::span<std::byte> buffer, [[maybe_unused]] std::error_code& ec)
  -> std::size_t
{
  return 0;
}

///
///
auto bare_device::do_write_some(const std::span<const std::byte> buffer, [[maybe_unused]] std::error_code& ec)
  -> std::size_t
{
  return buffer.size();
}

///
/// Collects the error records threaded_io logs on the networking's channel, through the
/// log's callback sink, and clears the callback again on destruction. Declare
/// it before the session, so the session ends first and drains into it.
///
class log_tap final
{
public: // Structors
  log_tap();
  ~log_tap();
  log_tap(const log_tap&) = delete;
  log_tap(log_tap&&) = delete;
  auto operator=(const log_tap&) -> log_tap& = delete;
  auto operator=(log_tap&&) -> log_tap& = delete;

public: // Methods
  ///
  /// A configuration with only the callback sink, so the test output stays clean.
  ///
  [[nodiscard]] static auto config() -> arude::log_config;

  ///
  /// The messages collected, in order.
  ///
  [[nodiscard]] auto messages() const -> std::vector<std::string>;

private: // Typedefs
  struct state final
  {
    std::mutex mutex;
    std::vector<std::string> messages;
  };

private: // Variables
  std::shared_ptr<state> state_ = std::make_shared<state>();
};

///
///
log_tap::log_tap()
{
  arude::detail::log_callback(
    [state = state_](const arude::log_record& record) -> void
    {
      // Only the transport's own: records logged before a session started, by
      // earlier tests, are replayed when one starts.
      if(
        record.channel == "arude.net" &&
        record.level == arude::log_level::error &&
        record.message.starts_with("threaded_io: "))
      {
        const auto lock = std::scoped_lock{state->mutex};
        state->messages.emplace_back(record.message);
      }
    });
}

///
///
log_tap::~log_tap()
{
  arude::detail::log_callback({});
}

///
///
auto log_tap::config() -> arude::log_config
{
  auto config = arude::log_config{};
  config.console.reset();
  config.callback = arude::log_config::callback_sink{};
  return config;
}

///
///
auto log_tap::messages() const -> std::vector<std::string>
{
  const auto lock = std::scoped_lock{state_->mutex};
  return state_->messages;
}

///
/// A threaded_io on side 0 of a fresh wire, which a test plays side 1 of.
///
// A struct, not a class: the bundle every scenario reaches into.
struct device_fixture final
{
  explicit device_fixture(fake_options device = {}, arude::net::threaded_io_config config = {});

  asio::io_context context;
  std::shared_ptr<fake_wire> wire;
  std::unique_ptr<arude::net::threaded_io> io;
};

///
///
device_fixture::device_fixture(const fake_options device, const arude::net::threaded_io_config config)
  : wire{std::make_shared<fake_wire>(device)}
  , io{std::make_unique<arude::net::threaded_io>(
      context.get_executor(), std::make_unique<fake_device>(wire, 0, device.granularity), config)}
{
}

///
/// What an asynchronous operation completed with.
///
using outcome_t = std::optional<std::pair<std::error_code, std::size_t>>;

///
/// A handler that stores its outcome.
///
auto store_in(outcome_t& outcome)
{
  return [&outcome](const std::error_code ec, const std::size_t bytes) -> void { outcome.emplace(ec, bytes); };
}

///
/// Text of a byte buffer's first bytes.
///
auto text_of(const std::span<const std::byte> bytes, const std::size_t size) -> std::string
{
  auto text = std::string{};
  for(const auto b : bytes.first(size))
  {
    text.push_back(static_cast<char>(b));
  }
  return text;
}

///
/// Bytes of a string, for writing.
///
auto bytes_of(const std::string_view text) -> asio::const_buffer
{
  return asio::buffer(text.data(), text.size());
}

} // namespace

SCENARIO("a threaded_io carries bytes both ways asynchronously", "[net][threaded_io]")
{
  auto fixture = device_fixture{};
  auto& io = *fixture.io;

  WHEN("it reads what the peer sends")
  {
    fixture.wire->feed(0, "hello");
    auto buffer = std::array<std::byte, 16>{};
    auto outcome = outcome_t{};
    io.async_read_some(asio::buffer(buffer), store_in(outcome));
    REQUIRE(run_until(fixture.context, [&outcome] -> bool { return outcome.has_value(); }));

    THEN("the bytes arrive")
    {
      // NOLINTBEGIN(bugprone-unchecked-optional-access): checked by the REQUIRE above.
      CHECK_FALSE(outcome->first);
      CHECK(text_of(buffer, outcome->second) == "hello");
      // NOLINTEND(bugprone-unchecked-optional-access)
    }
  }

  WHEN("it writes several buffers at once")
  {
    const auto parts = std::array{bytes_of("head"), bytes_of("er+body")};
    auto outcome = outcome_t{};
    io.async_write_some(parts, store_in(outcome));
    REQUIRE(run_until(fixture.context, [&outcome] -> bool { return outcome.has_value(); }));

    THEN("they reach the device gathered into one write")
    {
      // NOLINTNEXTLINE(bugprone-unchecked-optional-access): checked by the REQUIRE above.
      CHECK(outcome->second == 11);
      CHECK(fixture.wire->take(0, 11) == "header+body");
      CHECK(fixture.wire->stats(0).writes == std::vector<std::size_t>{11});
    }
  }

  WHEN("it describes itself")
  {
    THEN("it passes on the device's description and its executor")
    {
      CHECK(io.description() == "fake 0");
      CHECK(io.get_executor() == fixture.context.get_executor());
      CHECK(io.is_open());
    }
  }

  WHEN("an operation has nothing to transfer")
  {
    auto read = outcome_t{};
    auto written = outcome_t{};
    io.async_read_some(asio::mutable_buffer{}, store_in(read));
    io.async_write_some(asio::const_buffer{}, store_in(written));

    THEN("it completes with nothing, and not from inside the call")
    {
      CHECK_FALSE(read.has_value());
      CHECK_FALSE(written.has_value());
      REQUIRE(run_until(fixture.context, [&] -> bool { return read.has_value() && written.has_value(); }));
      // NOLINTBEGIN(bugprone-unchecked-optional-access): checked by the REQUIRE above.
      CHECK(*read == std::pair{std::error_code{}, std::size_t{0}});
      CHECK(*written == std::pair{std::error_code{}, std::size_t{0}});
      // NOLINTEND(bugprone-unchecked-optional-access)
    }
  }

  WHEN("a second read starts while one waits")
  {
    auto buffer = std::array<std::byte, 4>{};
    auto first = outcome_t{};
    auto second = outcome_t{};
    io.async_read_some(asio::buffer(buffer), store_in(first));
    io.async_read_some(asio::buffer(buffer), store_in(second));
    REQUIRE(run_until(fixture.context, [&second] -> bool { return second.has_value(); }));

    THEN("the second is refused and the first goes on")
    {
      // NOLINTNEXTLINE(bugprone-unchecked-optional-access): checked by the REQUIRE above.
      CHECK(second->first == asio::error::already_started);
      fixture.wire->feed(0, "late");
      REQUIRE(run_until(fixture.context, [&first] -> bool { return first.has_value(); }));
      CHECK(text_of(buffer, 4) == "late");
    }
  }
}

SCENARIO("a threaded_io reads from the device in whole chunks", "[net][threaded_io]")
{
  auto fixture = device_fixture{fake_options{.granularity = 64}, arude::net::threaded_io_config{.read_chunk = 100}};
  auto& io = *fixture.io;

  WHEN("the peer sends more than each read asks for")
  {
    fixture.wire->feed(0, "abcdefghij");
    auto text = std::string(10, '\0');
    for(auto offset = std::size_t{0}; offset < text.size(); offset += 3)
    {
      const auto size = std::min(std::size_t{3}, text.size() - offset);
      REQUIRE(io.read_some(asio::buffer(std::next(text.data(), static_cast<std::ptrdiff_t>(offset)), size)) == size);
    }

    THEN("the device was asked once, for whole packets, and the rest came from what it read")
    {
      CHECK(text == "abcdefghij");
      const auto stats = fixture.wire->stats(0);
      CHECK(stats.reads == 1);
      CHECK(stats.largest_read == 128);
    }
  }
}

SCENARIO("a threaded_io's blocking half goes through its workers", "[net][threaded_io]")
{
  auto fixture = device_fixture{fake_options{.max_write = 3}};
  auto& io = *fixture.io;

  WHEN("a write is longer than the device takes at a time")
  {
    REQUIRE(asio::write(io, bytes_of("blocking")) == 8);

    THEN("it goes out in pieces, in order")
    {
      CHECK(fixture.wire->take(0, 8) == "blocking");
      CHECK(fixture.wire->stats(0).writes == std::vector<std::size_t>{3, 3, 2});
    }
  }

  WHEN("a read waits for the peer")
  {
    const auto reader = std::jthread{
      [&fixture] -> void
      {
        std::this_thread::sleep_for(30ms);
        fixture.wire->feed(0, "abc");
      }};
    auto text = std::string(3, '\0');
    REQUIRE(asio::read(io, asio::buffer(text)) == 3);

    THEN("it gets the bytes once they come, across the device's poll intervals")
    {
      CHECK(text == "abc");
      CHECK(fixture.wire->stats(0).reads >= 1);
    }
  }

  WHEN("a blocking read or write has nothing to transfer")
  {
    auto ec = std::error_code{};

    THEN("it returns at once")
    {
      CHECK(io.read_some(asio::mutable_buffer{}, ec) == 0);
      CHECK_FALSE(ec);
      CHECK(io.write_some(asio::const_buffer{}, ec) == 0);
      CHECK_FALSE(ec);
    }
  }

  WHEN("a blocking read starts while an asynchronous one waits")
  {
    auto buffer = std::array<std::byte, 4>{};
    auto outcome = outcome_t{};
    io.async_read_some(asio::buffer(buffer), store_in(outcome));
    auto ec = std::error_code{};

    THEN("it is refused")
    {
      CHECK(io.read_some(asio::buffer(buffer), ec) == 0);
      CHECK(ec == asio::error::already_started);
    }
  }

  WHEN("the transport is closed from another thread during a blocking read")
  {
    const auto closer = std::jthread{
      [&fixture] -> void
      {
        // No REQUIRE off the test's thread: Catch2's assertions are not thread-safe.
        std::ignore = fixture.wire->wait_in_call(0);
        fixture.io->close();
      }};
    auto buffer = std::array<std::byte, 4>{};
    auto ec = std::error_code{};
    const auto bytes = io.read_some(asio::buffer(buffer), ec);

    THEN("the read ends, aborted")
    {
      CHECK(bytes == 0);
      CHECK(ec == asio::error::operation_aborted);
    }
  }
}

SCENARIO("a threaded_io cancels without losing bytes", "[net][threaded_io]")
{
  const auto interruptible = GENERATE(true, false);
  auto fixture = device_fixture{fake_options{.interruptible = interruptible}};
  auto& io = *fixture.io;

  WHEN("a waiting read is cancelled, and the peer sends afterwards")
  {
    auto buffer = std::array<std::byte, 8>{};
    auto first = outcome_t{};
    io.async_read_some(asio::buffer(buffer), store_in(first));
    REQUIRE(fixture.wire->wait_in_call(0));
    io.cancel();
    REQUIRE(run_until(fixture.context, [&first] -> bool { return first.has_value(); }));
    fixture.wire->feed(0, "kept");
    auto second = outcome_t{};
    io.async_read_some(asio::buffer(buffer), store_in(second));
    REQUIRE(run_until(fixture.context, [&second] -> bool { return second.has_value(); }));

    THEN("the first is aborted and the next gets the bytes")
    {
      // NOLINTBEGIN(bugprone-unchecked-optional-access): checked by the REQUIREs above.
      CHECK(first->first == asio::error::operation_aborted);
      CHECK_FALSE(second->first);
      CHECK(text_of(buffer, second->second) == "kept");
      // NOLINTEND(bugprone-unchecked-optional-access)
    }
  }

  WHEN("a read is cancelled through its cancellation slot")
  {
    auto signal = asio::cancellation_signal{};
    auto buffer = std::array<std::byte, 8>{};
    auto outcome = outcome_t{};
    io.async_read_some(asio::buffer(buffer), asio::bind_cancellation_slot(signal.slot(), store_in(outcome)));
    signal.emit(asio::cancellation_type::none);
    signal.emit(asio::cancellation_type::terminal);
    REQUIRE(run_until(fixture.context, [&outcome] -> bool { return outcome.has_value(); }));

    THEN("it is aborted, and a late signal does nothing")
    {
      // NOLINTNEXTLINE(bugprone-unchecked-optional-access): checked by the REQUIRE above.
      CHECK(outcome->first == asio::error::operation_aborted);
      signal.emit(asio::cancellation_type::terminal);
      fixture.wire->feed(0, "next");
      auto next = outcome_t{};
      io.async_read_some(asio::buffer(buffer), store_in(next));
      REQUIRE(run_until(fixture.context, [&next] -> bool { return next.has_value(); }));
      CHECK(text_of(buffer, 4) == "next");
    }
  }
}

SCENARIO("a threaded_io cancels a write the device has started only when it returns", "[net][threaded_io]")
{
  const auto interruptible = GENERATE(true, false);
  auto fixture = device_fixture{
    fake_options{.interruptible = interruptible, .capacity = 4}
  };
  auto& io = *fixture.io;
  // Fills the wire, so that the next write waits inside the device.
  REQUIRE(asio::write(io, bytes_of("full")) == 4);

  WHEN("the waiting write is cancelled")
  {
    auto outcome = outcome_t{};
    io.async_write_some(bytes_of("more"), store_in(outcome));
    REQUIRE(fixture.wire->wait_in_call(0));
    io.cancel();
    REQUIRE(run_until(fixture.context, [&outcome] -> bool { return outcome.has_value(); }));

    THEN("it ends aborted, nothing of it having gone out")
    {
      // NOLINTNEXTLINE(bugprone-unchecked-optional-access): checked by the REQUIRE above.
      CHECK(outcome->first == asio::error::operation_aborted);
      CHECK(fixture.wire->take(0) == "full");
      CHECK(fixture.wire->stats(0).interrupts >= 1);
    }
  }

  WHEN("the waiting write is cancelled through its slot")
  {
    auto signal = asio::cancellation_signal{};
    auto outcome = outcome_t{};
    io.async_write_some(bytes_of("more"), asio::bind_cancellation_slot(signal.slot(), store_in(outcome)));
    REQUIRE(fixture.wire->wait_in_call(0));
    signal.emit(asio::cancellation_type::terminal);
    REQUIRE(run_until(fixture.context, [&outcome] -> bool { return outcome.has_value(); }));

    THEN("it ends aborted as well")
    {
      // NOLINTNEXTLINE(bugprone-unchecked-optional-access): checked by the REQUIRE above.
      CHECK(outcome->first == asio::error::operation_aborted);
    }
  }

  WHEN("the peer drains the wire while the write waits")
  {
    auto outcome = outcome_t{};
    io.async_write_some(bytes_of("more"), store_in(outcome));
    REQUIRE(fixture.wire->wait_in_call(0));
    CHECK(fixture.wire->take(0) == "full");
    REQUIRE(run_until(fixture.context, [&outcome] -> bool { return outcome.has_value(); }));

    THEN("the write goes out")
    {
      // NOLINTNEXTLINE(bugprone-unchecked-optional-access): checked by the REQUIRE above.
      CHECK(outcome->second == 4);
      CHECK(fixture.wire->take(0) == "more");
    }
  }

  WHEN("a second write starts while one waits in the device")
  {
    auto first = outcome_t{};
    auto second = outcome_t{};
    io.async_write_some(bytes_of("more"), store_in(first));
    REQUIRE(fixture.wire->wait_in_call(0));
    io.async_write_some(bytes_of("again"), store_in(second));
    auto ec = std::error_code{};
    const auto blocking = io.write_some(bytes_of("again"), ec);
    REQUIRE(run_until(fixture.context, [&second] -> bool { return second.has_value(); }));

    THEN("both the asynchronous and the blocking one are refused")
    {
      // NOLINTNEXTLINE(bugprone-unchecked-optional-access): checked by the REQUIRE above.
      CHECK(second->first == asio::error::already_started);
      CHECK(blocking == 0);
      CHECK(ec == asio::error::already_started);
    }
  }
}

SCENARIO("a threaded_io cancels a write that has not reached the device", "[net][threaded_io]")
{
  auto fixture = device_fixture{fake_options{.capacity = 4}};
  auto& io = *fixture.io;
  auto signal = asio::cancellation_signal{};
  auto outcome = outcome_t{};

  WHEN("a write is cancelled before its worker takes it")
  {
    // The worker starts with the write, so the cancellation, under the same
    // lock as the start, reaches it either before or inside the device; both
    // end aborted.
    io.async_write_some(bytes_of("full+more"), asio::bind_cancellation_slot(signal.slot(), store_in(outcome)));
    signal.emit(asio::cancellation_type::terminal);
    REQUIRE(run_until(fixture.context, [&outcome] -> bool { return outcome.has_value(); }));

    THEN("it completes; at most what fits went out")
    {
      // NOLINTNEXTLINE(bugprone-unchecked-optional-access): checked by the REQUIRE above.
      CHECK((outcome->first == asio::error::operation_aborted || outcome->second <= 4));
    }
  }
}

SCENARIO("a threaded_io closes with the device's calls finished", "[net][threaded_io]")
{
  const auto interruptible = GENERATE(true, false);
  auto fixture = device_fixture{
    fake_options{.interruptible = interruptible, .capacity = 4}
  };
  auto& io = *fixture.io;

  WHEN("it closes with a read and a write waiting in the device")
  {
    REQUIRE(asio::write(io, bytes_of("full")) == 4);
    auto buffer = std::array<std::byte, 4>{};
    auto read = outcome_t{};
    auto written = outcome_t{};
    io.async_read_some(asio::buffer(buffer), store_in(read));
    io.async_write_some(bytes_of("more"), store_in(written));
    REQUIRE(fixture.wire->wait_in_call(0));
    io.close();
    io.close();
    REQUIRE(run_until(fixture.context, [&] -> bool { return read.has_value() && written.has_value(); }));

    THEN("both end aborted, and the device closed once with nothing in progress")
    {
      // NOLINTBEGIN(bugprone-unchecked-optional-access): checked by the REQUIRE above.
      CHECK(read->first == asio::error::operation_aborted);
      CHECK(written->first == asio::error::operation_aborted);
      // NOLINTEND(bugprone-unchecked-optional-access)
      const auto stats = fixture.wire->stats(0);
      CHECK(stats.closes == 1);
      CHECK_FALSE(stats.closed_during_call);
      CHECK_FALSE(io.is_open());
    }
  }

  WHEN("it is used after closing")
  {
    io.close();
    auto buffer = std::array<std::byte, 4>{};
    auto ec = std::error_code{};
    auto outcome = outcome_t{};
    auto read = outcome_t{};
    io.async_write_some(bytes_of("x"), store_in(outcome));
    io.async_read_some(asio::buffer(buffer), store_in(read));
    REQUIRE(run_until(fixture.context, [&] -> bool { return outcome.has_value() && read.has_value(); }));

    THEN("everything fails with bad_descriptor")
    {
      // NOLINTBEGIN(bugprone-unchecked-optional-access): checked by the REQUIRE above.
      CHECK(outcome->first == asio::error::bad_descriptor);
      CHECK(read->first == asio::error::bad_descriptor);
      // NOLINTEND(bugprone-unchecked-optional-access)
      CHECK(io.read_some(asio::buffer(buffer), ec) == 0);
      CHECK(ec == asio::error::bad_descriptor);
      CHECK(io.write_some(bytes_of("x"), ec) == 0);
      CHECK(ec == asio::error::bad_descriptor);
    }
  }

  WHEN("it is destroyed without being used")
  {
    fixture.io.reset();

    THEN("the device is closed")
    {
      CHECK(fixture.wire->stats(0).closes == 1);
    }
  }
}

SCENARIO("a threaded_io reports the device's errors", "[net][threaded_io]")
{
  auto fixture = device_fixture{};
  auto& io = *fixture.io;
  auto buffer = std::array<std::byte, 8>{};
  auto ec = std::error_code{};

  WHEN("the peer ends the stream after sending")
  {
    fixture.wire->feed(0, "bye");
    fixture.wire->hang_up(0);

    THEN("a read gets the bytes, then the end of the stream")
    {
      CHECK(io.read_some(asio::buffer(buffer), ec) == 3);
      CHECK_FALSE(ec);
      CHECK(io.read_some(asio::buffer(buffer), ec) == 0);
      CHECK(ec == asio::error::eof);
      try
      {
        std::ignore = io.read_some(asio::buffer(buffer));
        FAIL("read_some did not throw");
      }
      catch(const arude::exception<std::error_code>& e)
      {
        CHECK(e.data() == asio::error::eof);
      }
    }
  }

  WHEN("the device vanishes")
  {
    fixture.wire->sever();
    auto read = outcome_t{};
    auto written = outcome_t{};
    io.async_read_some(asio::buffer(buffer), store_in(read));
    io.async_write_some(bytes_of("x"), store_in(written));
    REQUIRE(run_until(fixture.context, [&] -> bool { return read.has_value() && written.has_value(); }));

    THEN("both directions fail with connection_reset")
    {
      // NOLINTBEGIN(bugprone-unchecked-optional-access): checked by the REQUIRE above.
      CHECK(read->first == asio::error::connection_reset);
      CHECK(written->first == asio::error::connection_reset);
      // NOLINTEND(bugprone-unchecked-optional-access)
    }
  }

  WHEN("the device throws")
  {
    fixture.wire->throw_on_calls();
    const auto errors = log_tap{};
    auto read_bytes = std::size_t{1};
    auto read_ec = std::error_code{};
    auto written_bytes = std::size_t{1};
    auto written_ec = std::error_code{};
    {
      // Ending the session drains the log, so the records are all in before the checks.
      const auto session = arude::log_session::start(log_tap::config());
      read_bytes = io.read_some(asio::buffer(buffer), read_ec);
      written_bytes = io.write_some(bytes_of("x"), written_ec);
      fixture.io.reset();
    }

    THEN("reads and writes fail with io_error rather than ending the process, and every exception is logged")
    {
      CHECK(read_bytes == 0);
      CHECK(read_ec == std::errc::io_error);
      CHECK(written_bytes == 0);
      CHECK(written_ec == std::errc::io_error);
      const auto messages = errors.messages();
      REQUIRE(messages.size() == 4);
      CHECK(messages.at(0).starts_with("threaded_io: fake 0 failed reading: "));
      CHECK(messages.at(0).contains("the device failed"));
      CHECK(messages.at(1).starts_with("threaded_io: fake 0 failed writing: "));
      // The dtor closes: the interrupt fails without stopping the close, and
      // the device's own close fails where the dtor cannot throw.
      CHECK(messages.at(2).starts_with("threaded_io: fake 0 failed interrupting: "));
      CHECK(messages.at(3).starts_with("threaded_io: fake 0 failed closing: "));
    }
  }
}

SCENARIO("a threaded_io lets go of handlers whose context shuts down", "[net][threaded_io]")
{
  const auto wire = std::make_shared<fake_wire>(fake_options{.capacity = 4});
  auto watch = std::weak_ptr<arude::net::threaded_io>{};

  WHEN("the context is destroyed while a handler that owns the transport waits")
  {
    {
      auto context = asio::io_context{};
      auto io =
        std::make_shared<arude::net::threaded_io>(context.get_executor(), std::make_unique<fake_device>(wire, 0, 1));
      watch = io;
      const auto buffer = std::make_shared<std::array<std::byte, 4>>();
      io->async_read_some(
        asio::buffer(*buffer),
        [io, buffer]([[maybe_unused]] const std::error_code ec, [[maybe_unused]] const std::size_t bytes) -> void {});
      // A write waits in the device as well, the wire being full.
      REQUIRE(asio::write(*io, bytes_of("full")) == 4);
      io->async_write_some(
        bytes_of("more"),
        [io]([[maybe_unused]] const std::error_code ec, [[maybe_unused]] const std::size_t bytes) -> void {});
      REQUIRE(wire->wait_in_call(0, 2));
      io.reset();
    }

    THEN("the handler, and with it the transport, is freed and the device closed")
    {
      CHECK(watch.expired());
      CHECK(wire->stats(0).closes == 1);
    }
  }
}

SCENARIO("a threaded_io insists on a device", "[net][threaded_io]")
{
  auto context = asio::io_context{};

  WHEN("it is given none")
  {
    THEN("it throws")
    {
      CHECK_THROWS_AS(arude::net::threaded_io(context.get_executor(), nullptr), arude::exception<>);
    }
  }

  WHEN("a device leaves out the optional calls")
  {
    auto io = arude::net::threaded_io{context.get_executor(), std::make_unique<bare_device>()};

    THEN("reads of any size and an interrupt that does nothing serve")
    {
      REQUIRE(asio::write(io, bytes_of("anything")) == 8);
      io.close();
    }
  }

  WHEN("a device is called with nothing to transfer")
  {
    auto device = bare_device{};
    auto ec = std::make_error_code(std::errc::io_error);

    THEN("it is not bothered, and the error is cleared")
    {
      CHECK(device.read_some({}, ec) == 0);
      CHECK_FALSE(ec);
      ec = std::make_error_code(std::errc::io_error);
      CHECK(device.write_some({}, ec) == 0);
      CHECK_FALSE(ec);
    }
  }
}

SCENARIO("com_prot runs over two threaded_ios", "[net][threaded_io][com_prot]")
{
  auto context = asio::io_context{};
  const auto wire = std::make_shared<fake_wire>(fake_options{.granularity = 64, .max_write = 512, .capacity = 4096});
  auto client = arude::net::com_prot{context.get_executor()};
  auto host = arude::net::com_prot{context.get_executor()};
  auto host_events = com_prot_test::recorder{host, {1}};
  host.host(
    std::make_unique<arude::net::threaded_io>(context.get_executor(), std::make_unique<fake_device>(wire, 1, 64)));
  client.connect(
    std::make_unique<arude::net::threaded_io>(context.get_executor(), std::make_unique<fake_device>(wire, 0, 64)));
  REQUIRE(run_until(
    context,
    [&] -> bool
    {
      return client.state() == arude::net::com_state::connected && host.state() == arude::net::com_state::connected;
    }));

  WHEN("the client sends messages small and large")
  {
    static constexpr auto count = std::uint32_t{50};
    for(auto i = std::uint32_t{0}; i < count; ++i)
    {
      client.send(arude::net::message_id_t{1}, com_prot_test::numbered(i, i % 5 == 0 ? 20000 : 4 + i));
    }
    REQUIRE(run_until(context, [&host_events] -> bool { return host_events.message_count() == count; }, 10s));

    THEN("the host gets them all, in order")
    {
      const auto numbers = host_events.numbers();
      for(auto i = std::uint32_t{0}; i < count; ++i)
      {
        CHECK(numbers.at(i) == i);
      }
    }
  }

  WHEN("the client closes")
  {
    client.close();
    // Waits for the event, which is delivered after the state changes.
    REQUIRE(run_until(
      context,
      [&] -> bool { return client.state() == arude::net::com_state::closed && host_events.closed().size() == 1; }));

    THEN("both end closed, the host told why")
    {
      const auto closed = host_events.closed();
      CHECK(host.state() == arude::net::com_state::closed);
      CHECK(closed.front().reason == arude::net::close_reason::normal);
      CHECK(closed.front().by_peer);
    }
  }
}
