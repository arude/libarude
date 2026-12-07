///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// com_bridge between in-memory ends: forwarding, each impairment, holding and
/// dropping, closing, and com_prot over an impaired, cut and noisy link.
///

#include "arude/exception.hpp"
#include "arude/net/com_bridge.hpp"
#include "arude/net/com_io.hpp"
#include "arude/net/com_prot.hpp"
#include "arude/net/com_prot_types.hpp"
#include "arude/net/memory_io.hpp"
#include "test/net/com_prot_harness.hpp"

#include <asio/buffer.hpp>
#include <asio/error.hpp>
#include <asio/executor_work_guard.hpp>
#include <asio/io_context.hpp>
#include <asio/read.hpp>
#include <asio/write.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <span>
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
using arude::net::bridge_direction;
using arude::net::bridge_flow;
using com_prot_test::wait_until;

///
/// Everything a bridge reported, safe to read from the test's thread.
///
class bridge_recorder final
{
public: // Methods
  ///
  /// Connects to a bridge's signals; the bridge must not outlive this.
  ///
  auto watch(arude::net::com_bridge& bridge) -> void;

  ///
  /// The sizes of the pieces handed on in one direction, in order.
  ///
  [[nodiscard]] auto pieces(bridge_direction direction) const -> std::vector<std::size_t>;

  ///
  /// The bytes handed on in one direction, as text.
  ///
  [[nodiscard]] auto text(bridge_direction direction) const -> std::string;

  ///
  /// Why the bridge closed, if it did.
  ///
  [[nodiscard]] auto closed() const -> std::vector<std::error_code>;

private: // Variables
  mutable std::mutex mutex_;
  std::array<std::vector<std::size_t>, 2> pieces_;
  std::array<std::string, 2> text_;
  std::vector<std::error_code> closed_;
};

///
///
auto bridge_recorder::watch(arude::net::com_bridge& bridge) -> void
{
  std::ignore = bridge.sigs().on_data.connect(
    [this](const bridge_direction direction, const std::span<const std::byte> bytes) -> void
    {
      const auto lock = std::scoped_lock{mutex_};
      const auto index = static_cast<std::size_t>(direction);
      pieces_.at(index).push_back(bytes.size());
      for(const auto b : bytes)
      {
        text_.at(index).push_back(static_cast<char>(b));
      }
    });
  std::ignore = bridge.sigs().on_closed.connect(
    [this](const std::error_code& ec) -> void
    {
      const auto lock = std::scoped_lock{mutex_};
      closed_.push_back(ec);
    });
}

///
///
auto bridge_recorder::pieces(const bridge_direction direction) const -> std::vector<std::size_t>
{
  const auto lock = std::scoped_lock{mutex_};
  return pieces_.at(static_cast<std::size_t>(direction));
}

///
///
auto bridge_recorder::text(const bridge_direction direction) const -> std::string
{
  const auto lock = std::scoped_lock{mutex_};
  return text_.at(static_cast<std::size_t>(direction));
}

///
///
auto bridge_recorder::closed() const -> std::vector<std::error_code>
{
  const auto lock = std::scoped_lock{mutex_};
  return closed_;
}

///
/// Runs a context on a thread of its own until destroyed, even with no work.
///
class context_thread final
{
public: // Structors
  explicit context_thread(asio::io_context& context);
  ~context_thread() noexcept;
  context_thread(const context_thread&) = delete;
  context_thread(context_thread&&) = delete;
  auto operator=(const context_thread&) -> context_thread& = delete;
  auto operator=(context_thread&&) -> context_thread& = delete;

private: // Variables
  asio::io_context* context_;
  asio::executor_work_guard<asio::io_context::executor_type> work_;
  std::thread thread_;
};

///
///
context_thread::context_thread(asio::io_context& context)
  : context_{&context}
  , work_{context.get_executor()}
  , thread_{[this] -> void { context_->run(); }}
{
}

///
///
context_thread::~context_thread() noexcept
{
  work_.reset();
  context_->stop();
  thread_.join();
}

///
/// A bridged pair whose bridge runs on a context of its own thread, so the
/// test drives the ends with blocking calls.
///
// A struct, not a class: the bundle every scenario reaches into.
struct bridge_fixture final
{
  explicit bridge_fixture(
    const arude::net::com_bridge_config& config = {}, std::size_t capacity = std::size_t{64} * 1024);

  ///
  /// Statistics of one direction.
  ///
  [[nodiscard]] auto stats(bridge_direction direction) const -> arude::net::bridge_stats;

  asio::io_context context;
  // Ahead of the pair, so it outlives the bridge it is connected to.
  bridge_recorder recorded;
  arude::net::bridged_pair pair;
  // Last, so the context stops before anything else goes.
  std::optional<context_thread> runner;
};

///
///
bridge_fixture::bridge_fixture(const arude::net::com_bridge_config& config, const std::size_t capacity)
  : pair{arude::net::com_bridge::make_pair(context.get_executor(), config, capacity)}
{
  recorded.watch(*pair.bridge);
  runner.emplace(context);
}

///
///
auto bridge_fixture::stats(const bridge_direction direction) const -> arude::net::bridge_stats
{
  return pair.bridge->stats(direction);
}

///
/// Bytes of a string, for writing.
///
auto bytes_of(const std::string_view text) -> asio::const_buffer
{
  return asio::buffer(text.data(), text.size());
}

///
/// Reads exactly a number of bytes from an end, as text.
///
auto read_text(arude::net::com_io& io, const std::size_t size) -> std::string
{
  auto text = std::string(size, '\0');
  asio::read(io, asio::buffer(text));
  return text;
}

///
/// A text of a given size, every byte different from its neighbours.
///
auto sample(const std::size_t size) -> std::string
{
  auto text = std::string(size, '\0');
  for(auto i = std::size_t{0}; i < size; ++i)
  {
    text.at(i) = static_cast<char>('a' + (i % 26));
  }
  return text;
}

///
/// Reads an end until it reports an error.
///
auto read_to_error(arude::net::com_io& io) -> std::error_code
{
  auto ec = std::error_code{};
  auto buffer = std::array<std::byte, 64>{};
  while(!ec)
  {
    std::ignore = io.read_some(asio::buffer(buffer), ec);
  }
  return ec;
}

} // namespace

SCENARIO("a com_bridge forwards bytes both ways", "[net][com_bridge]")
{
  auto fixture = bridge_fixture{};
  auto& first = *fixture.pair.first;
  auto& second = *fixture.pair.second;

  WHEN("each end writes")
  {
    asio::write(first, bytes_of("hello"));
    asio::write(second, bytes_of("world!"));
    const auto at_second = read_text(second, 5);
    const auto at_first = read_text(first, 6);

    THEN("the other end reads it, and the bridge saw and counted it")
    {
      CHECK(at_second == "hello");
      CHECK(at_first == "world!");
      REQUIRE(wait_until(
        [&fixture] -> bool { return fixture.stats(bridge_direction::second_to_first).bytes_forwarded == 6; }));
      CHECK(fixture.recorded.text(bridge_direction::first_to_second) == "hello");
      CHECK(fixture.recorded.text(bridge_direction::second_to_first) == "world!");
      const auto stats = fixture.stats(bridge_direction::first_to_second);
      CHECK(stats.bytes_forwarded == 5);
      CHECK(stats.bytes_dropped == 0);
      CHECK(stats.bytes_corrupted == 0);
      CHECK(stats.bytes_in_flight == 0);
    }
  }

  WHEN("it is started again")
  {
    fixture.pair.bridge->start();
    asio::write(first, bytes_of("once"));

    THEN("nothing changes, and every byte arrives once")
    {
      CHECK(read_text(second, 4) == "once");
    }
  }
}

SCENARIO("a com_bridge delays bytes by latency and line rate", "[net][com_bridge]")
{
  WHEN("a direction has latency")
  {
    auto fixture = bridge_fixture{{.first_to_second = {.latency = 60ms}}};
    const auto start = std::chrono::steady_clock::now();
    asio::write(*fixture.pair.first, bytes_of("late"));
    const auto text = read_text(*fixture.pair.second, 4);
    const auto elapsed = std::chrono::steady_clock::now() - start;

    THEN("the bytes arrive no earlier than the latency, and the other way is not delayed")
    {
      CHECK(text == "late");
      CHECK(elapsed >= 60ms);
      const auto back_start = std::chrono::steady_clock::now();
      asio::write(*fixture.pair.second, bytes_of("back"));
      CHECK(read_text(*fixture.pair.first, 4) == "back");
      CHECK(std::chrono::steady_clock::now() - back_start < 60ms);
    }
  }

  WHEN("a direction has a line rate, and some jitter")
  {
    auto fixture = bridge_fixture{{.first_to_second = {.jitter = 5ms, .bytes_per_second = 20000, .max_chunk = 100}}};
    const auto text = sample(2000);
    const auto start = std::chrono::steady_clock::now();
    asio::write(*fixture.pair.first, bytes_of(text));
    const auto received = read_text(*fixture.pair.second, text.size());
    const auto elapsed = std::chrono::steady_clock::now() - start;

    THEN("the bytes take as long as the rate needs, in order")
    {
      CHECK(received == text);
      CHECK(elapsed >= 95ms);
    }
  }
}

SCENARIO("a com_bridge cuts bytes into pieces", "[net][com_bridge]")
{
  auto fixture = bridge_fixture{{.first_to_second = {.max_chunk = 3}}};

  WHEN("ten bytes cross")
  {
    asio::write(*fixture.pair.first, bytes_of("0123456789"));
    const auto text = read_text(*fixture.pair.second, 10);

    THEN("they are handed on three at a time")
    {
      CHECK(text == "0123456789");
      CHECK(fixture.recorded.pieces(bridge_direction::first_to_second) == std::vector<std::size_t>{3, 3, 3, 1});
    }
  }

  WHEN("the impairment changes while it runs")
  {
    fixture.pair.bridge->impairment(bridge_direction::first_to_second, {.max_chunk = 5});
    asio::write(*fixture.pair.first, bytes_of("0123456789"));
    const auto text = read_text(*fixture.pair.second, 10);

    THEN("the bytes read afterwards follow the new one")
    {
      CHECK(text == "0123456789");
      CHECK(fixture.recorded.pieces(bridge_direction::first_to_second) == std::vector<std::size_t>{5, 5});
    }
  }
}

SCENARIO("a com_bridge flips bits", "[net][com_bridge]")
{
  WHEN("every byte is to be corrupted")
  {
    auto fixture = bridge_fixture{{.first_to_second = {.byte_error_rate = 1.0}}};
    const auto text = sample(100);
    asio::write(*fixture.pair.first, bytes_of(text));
    const auto received = read_text(*fixture.pair.second, text.size());

    THEN("each byte arrives with exactly one bit flipped, and is counted")
    {
      for(auto i = std::size_t{0}; i < text.size(); ++i)
      {
        const auto sent = static_cast<unsigned char>(text.at(i));
        const auto got = static_cast<unsigned char>(received.at(i));
        CHECK(std::popcount(static_cast<unsigned char>(sent ^ got)) == 1);
      }
      REQUIRE(wait_until(
        [&fixture] -> bool { return fixture.stats(bridge_direction::first_to_second).bytes_corrupted == 100; }));
    }
  }

  WHEN("a few bytes are to be corrupted, with the same seed twice")
  {
    static constexpr auto config =
      arude::net::com_bridge_config{.first_to_second = {.byte_error_rate = 0.05}, .seed = 42};
    const auto text = sample(2000);
    auto runs = std::array<std::string, 2>{};
    for(auto& run : runs)
    {
      auto fixture = bridge_fixture{config};
      asio::write(*fixture.pair.first, bytes_of(text));
      run = read_text(*fixture.pair.second, text.size());
    }

    THEN("both runs corrupt the same bytes, about as many as the rate says")
    {
      CHECK(runs.at(0) == runs.at(1));
      const auto differing = std::ranges::count_if(
        std::views::iota(std::size_t{0}, text.size()),
        [&](const std::size_t i) -> bool { return text.at(i) != runs.at(0).at(i); });
      CHECK(differing > 40);
      CHECK(differing < 200);
    }
  }
}

SCENARIO("a com_bridge holds and drops a direction's bytes", "[net][com_bridge]")
{
  auto fixture = bridge_fixture{{.max_in_flight = 100}, 64};
  auto& first = *fixture.pair.first;
  auto& second = *fixture.pair.second;

  WHEN("a direction is held")
  {
    fixture.pair.bridge->flow(bridge_direction::first_to_second, bridge_flow::hold);
    asio::write(first, bytes_of("wait"));
    REQUIRE(
      wait_until([&fixture] -> bool { return fixture.stats(bridge_direction::first_to_second).bytes_in_flight == 4; }));

    THEN("nothing crosses until it passes again")
    {
      std::this_thread::sleep_for(30ms);
      CHECK(fixture.stats(bridge_direction::first_to_second).bytes_forwarded == 0);
      fixture.pair.bridge->flow(bridge_direction::first_to_second, bridge_flow::pass);
      CHECK(read_text(second, 4) == "wait");
    }
  }

  WHEN("a held direction fills up")
  {
    fixture.pair.bridge->flow(bridge_direction::first_to_second, bridge_flow::hold);
    const auto text = sample(1000);
    const auto writer = std::jthread{[&first, &text] -> void { asio::write(first, bytes_of(text)); }};
    REQUIRE(wait_until(
      [&fixture] -> bool { return fixture.stats(bridge_direction::first_to_second).bytes_in_flight >= 100; }));
    std::this_thread::sleep_for(30ms);
    const auto held = fixture.stats(bridge_direction::first_to_second).bytes_in_flight;
    fixture.pair.bridge->flow(bridge_direction::first_to_second, bridge_flow::pass);
    const auto received = read_text(second, text.size());

    THEN("it stops reading, so the writer waits, and then everything arrives")
    {
      CHECK(held < 200);
      CHECK(received == text);
    }
  }

  WHEN("a direction drops")
  {
    fixture.pair.bridge->flow(bridge_direction::first_to_second, bridge_flow::drop);
    asio::write(first, bytes_of("lost"));
    REQUIRE(
      wait_until([&fixture] -> bool { return fixture.stats(bridge_direction::first_to_second).bytes_dropped == 4; }));
    fixture.pair.bridge->flow(bridge_direction::first_to_second, bridge_flow::pass);
    asio::write(first, bytes_of("kept"));

    THEN("what was written meanwhile is gone, and what comes after crosses")
    {
      CHECK(read_text(second, 4) == "kept");
    }
  }

  WHEN("a held direction drops")
  {
    fixture.pair.bridge->flow(bridge_direction::first_to_second, bridge_flow::hold);
    asio::write(first, bytes_of("held"));
    REQUIRE(
      wait_until([&fixture] -> bool { return fixture.stats(bridge_direction::first_to_second).bytes_in_flight == 4; }));
    fixture.pair.bridge->flow(bridge_direction::first_to_second, bridge_flow::drop);

    THEN("what it held is discarded")
    {
      REQUIRE(
        wait_until([&fixture] -> bool { return fixture.stats(bridge_direction::first_to_second).bytes_dropped == 4; }));
      CHECK(fixture.stats(bridge_direction::first_to_second).bytes_in_flight == 0);
    }
  }
}

SCENARIO("a com_bridge frees its line of what it drops", "[net][com_bridge]")
{
  // 1000 bytes take ten seconds at this rate.
  auto fixture = bridge_fixture{{.first_to_second = {.bytes_per_second = 100}}};

  WHEN("a backlog on a slow line is dropped, and the direction passes again")
  {
    asio::write(*fixture.pair.first, bytes_of(sample(1000)));
    REQUIRE(wait_until(
      [&fixture] -> bool { return fixture.stats(bridge_direction::first_to_second).bytes_in_flight == 1000; }));
    fixture.pair.bridge->flow(bridge_direction::first_to_second, bridge_flow::drop);
    REQUIRE(wait_until(
      [&fixture] -> bool { return fixture.stats(bridge_direction::first_to_second).bytes_dropped == 1000; }));
    fixture.pair.bridge->flow(bridge_direction::first_to_second, bridge_flow::pass);
    const auto start = std::chrono::steady_clock::now();
    asio::write(*fixture.pair.first, bytes_of("next"));

    THEN("the next bytes take their own time on the line, not the backlog's")
    {
      CHECK(read_text(*fixture.pair.second, 4) == "next");
      CHECK(std::chrono::steady_clock::now() - start < 2s);
    }
  }
}

SCENARIO("a com_bridge closes both ends", "[net][com_bridge]")
{
  auto fixture = bridge_fixture{};

  WHEN("it is closed")
  {
    fixture.pair.bridge->close();
    fixture.pair.bridge->close();

    THEN("both ends read the end of the stream, and the bridge says it was told to")
    {
      CHECK(read_to_error(*fixture.pair.first) == asio::error::eof);
      CHECK(read_to_error(*fixture.pair.second) == asio::error::eof);
      REQUIRE(wait_until([&fixture] -> bool { return !fixture.recorded.closed().empty(); }));
      CHECK(fixture.recorded.closed() == std::vector<std::error_code>{asio::error::operation_aborted});
    }
  }

  WHEN("one end closes after writing")
  {
    asio::write(*fixture.pair.first, bytes_of("bye"));
    fixture.pair.first->close();

    THEN("the other reads what was written, then the end of the stream")
    {
      CHECK(read_text(*fixture.pair.second, 3) == "bye");
      CHECK(read_to_error(*fixture.pair.second) == asio::error::eof);
      REQUIRE(wait_until([&fixture] -> bool { return !fixture.recorded.closed().empty(); }));
      CHECK(fixture.recorded.closed().front() == asio::error::eof);
    }
  }

  WHEN("the bridge is destroyed")
  {
    fixture.pair.bridge.reset();

    THEN("both ends read the end of the stream, and no signal comes")
    {
      CHECK(read_to_error(*fixture.pair.first) == asio::error::eof);
      CHECK(read_to_error(*fixture.pair.second) == asio::error::eof);
      CHECK(fixture.recorded.closed().empty());
    }
  }
}

SCENARIO("a com_bridge insists on two ends", "[net][com_bridge]")
{
  auto context = asio::io_context{};
  auto [a, b] = arude::net::memory_io::make_pair(context.get_executor());

  WHEN("an end is missing")
  {
    THEN("it throws")
    {
      CHECK_THROWS_AS(arude::net::com_bridge(context.get_executor(), std::move(a), nullptr), arude::exception<>);
    }
  }
}

SCENARIO("com_prot runs over a com_bridge", "[net][com_bridge][com_prot]")
{
  auto context = asio::io_context{};
  auto config = arude::net::com_prot_config{};
  config.keepalive = 50ms;
  auto client = arude::net::com_prot{context.get_executor(), config};
  auto host = arude::net::com_prot{context.get_executor(), config};
  auto client_events = com_prot_test::recorder{client, {1}};
  auto host_events = com_prot_test::recorder{host, {1}};
  auto [first, second, bridge] = arude::net::com_bridge::make_pair(
    context.get_executor(),
    {
      .first_to_second = {.latency = 2ms, .bytes_per_second = 2'000'000, .max_chunk = 61},
      .second_to_first = {.latency = 2ms, .max_chunk = 7}
  });
  client.connect(std::move(first));
  host.host(std::move(second));
  auto runner = std::optional<context_thread>{std::in_place, context};
  // Stops the context before the checks read what the sessions did.
  const auto stop = [&runner] -> void { runner.reset(); };
  REQUIRE(
    wait_until([&] -> bool { return client_events.connected().size() == 1 && host_events.connected().size() == 1; }));

  WHEN("the client sends over the impaired link")
  {
    static constexpr auto count = std::uint32_t{40};
    for(auto i = std::uint32_t{0}; i < count; ++i)
    {
      client.send(arude::net::message_id_t{1}, com_prot_test::numbered(i, i % 4 == 0 ? 3000 : 8));
    }
    const auto arrived = wait_until([&host_events] -> bool { return host_events.message_count() == count; }, 10s);
    stop();

    THEN("every message arrives, in order, in many small pieces")
    {
      REQUIRE(arrived);
      const auto numbers = host_events.numbers();
      for(auto i = std::uint32_t{0}; i < count; ++i)
      {
        CHECK(numbers.at(i) == i);
      }
      CHECK(bridge->stats(bridge_direction::first_to_second).bytes_forwarded > 30'000);
    }
  }

  WHEN("the cable is pulled")
  {
    bridge->flow(bridge_direction::first_to_second, bridge_flow::drop);
    bridge->flow(bridge_direction::second_to_first, bridge_flow::drop);
    const auto noticed = wait_until(
      [&] -> bool
      {
        return client.state() != arude::net::com_state::connected && host.state() != arude::net::com_state::connected;
      });
    stop();

    THEN("both sides notice from the silence alone")
    {
      CHECK(noticed);
      CHECK(bridge->stats(bridge_direction::first_to_second).bytes_dropped > 0);
    }
  }

  WHEN("the line turns noisy")
  {
    bridge->impairment(bridge_direction::first_to_second, {.byte_error_rate = 0.001});
    for(auto i = std::uint32_t{0}; i < 20; ++i)
    {
      client.send(arude::net::message_id_t{1}, com_prot_test::numbered(i, 2000));
    }
    const auto closed = wait_until([&host_events] -> bool { return !host_events.closed().empty(); });
    stop();

    THEN("the host's checksums catch it, and it ends the session")
    {
      REQUIRE(closed);
      CHECK(host_events.closed().front().reason == arude::net::close_reason::protocol_error);
      CHECK_FALSE(host_events.closed().front().by_peer);
    }
  }
}
