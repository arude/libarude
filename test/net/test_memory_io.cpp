///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "arude/exception.hpp"
#include "arude/net/com_io.hpp"
#include "arude/net/memory_io.hpp"

#include <asio/bind_cancellation_slot.hpp>
#include <asio/buffer.hpp>
#include <asio/cancellation_signal.hpp>
#include <asio/error.hpp>
#include <asio/io_context.hpp>
#include <asio/read.hpp>
#include <asio/steady_timer.hpp>
#include <asio/write.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace
{

///
/// Bytes of a string, for writing.
///
auto bytes_of(const std::string_view text) -> asio::const_buffer
{
  return asio::buffer(text.data(), text.size());
}

} // namespace

SCENARIO("a memory_io pair carries bytes both ways, blocking", "[net][memory_io]")
{
  auto context = asio::io_context{};
  auto [a, b] = arude::net::memory_io::make_pair(context.get_executor());

  WHEN("each end writes and the other reads")
  {
    REQUIRE(asio::write(*a, bytes_of("ping")) == 4);
    REQUIRE(asio::write(*b, bytes_of("pong!")) == 5);
    auto from_a = std::string(4, '\0');
    auto from_b = std::string(5, '\0');
    REQUIRE(asio::read(*b, asio::buffer(from_a)) == 4);
    REQUIRE(asio::read(*a, asio::buffer(from_b)) == 5);

    THEN("each reads what the other wrote")
    {
      CHECK(from_a == "ping");
      CHECK(from_b == "pong!");
    }
  }

  WHEN("the ends describe themselves")
  {
    THEN("they name the same link and different sides")
    {
      CHECK(a->description().starts_with("memory "));
      CHECK(a->description().ends_with("/a"));
      CHECK(b->description().ends_with("/b"));
      CHECK(a->is_open());
      CHECK(a->get_executor() == context.get_executor());
    }
  }

  WHEN("one end closes after writing")
  {
    asio::write(*a, bytes_of("last"));
    a->close();
    a->close();

    THEN("the other reads the bytes, then the end of the stream, and cannot write")
    {
      auto text = std::string(4, '\0');
      REQUIRE(asio::read(*b, asio::buffer(text)) == 4);
      CHECK(text == "last");
      auto ec = std::error_code{};
      auto more = std::array<char, 1>{};
      CHECK(b->read_some(asio::buffer(more), ec) == 0);
      CHECK(ec == asio::error::eof);
      CHECK(b->write_some(bytes_of("x"), ec) == 0);
      CHECK(ec == asio::error::broken_pipe);
      CHECK_FALSE(a->is_open());
      CHECK(a->read_some(asio::buffer(more), ec) == 0);
      CHECK(ec == asio::error::bad_descriptor);
      CHECK(a->write_some(bytes_of("x"), ec) == 0);
      CHECK(ec == asio::error::bad_descriptor);
    }
  }

  WHEN("the throwing read meets the end of the stream")
  {
    a->close();
    auto more = std::array<char, 1>{};

    THEN("it throws an arude::exception carrying the error code")
    {
      try
      {
        std::ignore = b->read_some(asio::buffer(more));
        FAIL("read_some did not throw");
      }
      catch(const arude::exception<std::error_code>& e)
      {
        CHECK(e.data() == asio::error::eof);
      }
    }
  }

  WHEN("the throwing write meets a closed peer")
  {
    b->close();

    THEN("it throws an arude::exception carrying the error code")
    {
      try
      {
        std::ignore = a->write_some(bytes_of("x"));
        FAIL("write_some did not throw");
      }
      catch(const arude::exception<std::error_code>& e)
      {
        CHECK(e.data() == asio::error::broken_pipe);
      }
    }
  }

  WHEN("empty buffers are read and written")
  {
    auto ec = std::error_code{};

    THEN("nothing happens and nothing fails")
    {
      CHECK(a->write_some(asio::const_buffer{}, ec) == 0);
      CHECK_FALSE(ec);
      CHECK(a->read_some(asio::mutable_buffer{}, ec) == 0);
      CHECK_FALSE(ec);
      CHECK(a->write_some(asio::const_buffer{}) == 0);
      CHECK(a->read_some(asio::mutable_buffer{}) == 0);
    }
  }
}

SCENARIO("a memory_io writer is held back by its capacity", "[net][memory_io]")
{
  auto context = asio::io_context{};
  auto [a, b] = arude::net::memory_io::make_pair(context.get_executor(), 8);

  WHEN("more is written than fits")
  {
    const auto text = std::string{"0123456789abcdef"};
    auto ec = std::error_code{};
    const auto first = a->write_some(asio::buffer(text), ec);

    THEN("a write takes only what fits, and a blocked writer resumes once the reader drains")
    {
      CHECK(first == 8);
      auto writer = std::thread{[&a, &text] -> void { asio::write(*a, asio::buffer(text.substr(8))); }};
      auto received = std::string(16, '\0');
      REQUIRE(asio::read(*b, asio::buffer(received)) == 16);
      writer.join();
      CHECK(received == text);
    }
  }
}

SCENARIO("a memory_io pair carries bytes both ways, asynchronously", "[net][memory_io]")
{
  auto context = asio::io_context{};
  auto [a, b] = arude::net::memory_io::make_pair(context.get_executor(), 4);

  WHEN("a coroutine writes more than the capacity and another reads it")
  {
    const auto text = std::string{"a longer message than four bytes"};
    auto received = std::string(text.size(), '\0');
    asio::async_write(*a, asio::buffer(text), [](std::error_code, std::size_t) -> void {});
    asio::async_read(*b, asio::buffer(received), [](std::error_code, std::size_t) -> void {});
    context.run();

    THEN("everything arrives in order")
    {
      CHECK(received == text);
    }
  }

  WHEN("an asynchronous read waits and the writer then closes")
  {
    auto result = std::error_code{};
    auto more = std::array<char, 4>{};
    b->async_read_some(asio::buffer(more), [&result](const std::error_code ec, std::size_t) -> void { result = ec; });
    context.poll();
    a->close();
    context.run();

    THEN("the read ends with the end of the stream")
    {
      CHECK(result == asio::error::eof);
    }
  }

  WHEN("operations wait and their end is cancelled")
  {
    auto read_result = std::error_code{};
    auto write_result = std::error_code{};
    auto more = std::array<char, 4>{};
    const auto text = std::string{"too long to fit"};
    // The pipe from a to b is now full, and the one from b to a empty.
    std::ignore = a->write_some(asio::buffer(text));
    a->async_read_some(
      asio::buffer(more), [&read_result](const std::error_code ec, std::size_t) -> void { read_result = ec; });
    a->async_write_some(
      asio::buffer(text), [&write_result](const std::error_code ec, std::size_t) -> void { write_result = ec; });
    context.poll();
    a->cancel();
    context.run();

    THEN("both end with operation_aborted and the end stays open")
    {
      CHECK(read_result == asio::error::operation_aborted);
      CHECK(write_result == asio::error::operation_aborted);
      CHECK(a->is_open());
    }
  }

  WHEN("operations wait and their end is closed")
  {
    auto read_result = std::error_code{};
    auto more = std::array<char, 4>{};
    a->async_read_some(
      asio::buffer(more), [&read_result](const std::error_code ec, std::size_t) -> void { read_result = ec; });
    context.poll();
    a->close();
    auto late_result = std::error_code{};
    a->async_write_some(
      bytes_of("x"), [&late_result](const std::error_code ec, std::size_t) -> void { late_result = ec; });
    context.run();

    THEN("the waiting one is aborted and a later one is refused")
    {
      CHECK(read_result == asio::error::operation_aborted);
      CHECK(late_result == asio::error::bad_descriptor);
    }
  }

  WHEN("a read is cancelled through its slot, as a timeout racing it would")
  {
    auto signal = asio::cancellation_signal{};
    auto result = std::error_code{};
    auto more = std::array<char, 4>{};
    b->async_read_some(
      asio::buffer(more),
      asio::bind_cancellation_slot(
        signal.slot(), [&result](const std::error_code ec, std::size_t) -> void { result = ec; }));
    auto timer = asio::steady_timer{context, std::chrono::milliseconds{5}};
    timer.async_wait([&signal](std::error_code) -> void { signal.emit(asio::cancellation_type::terminal); });
    context.run();

    THEN("the read ends with operation_aborted, so the context runs out")
    {
      CHECK(result == asio::error::operation_aborted);
    }
  }

  WHEN("a cancellation signal of type none reaches a waiting read")
  {
    auto signal = asio::cancellation_signal{};
    auto result = std::error_code{};
    auto more = std::array<char, 4>{};
    b->async_read_some(
      asio::buffer(more),
      asio::bind_cancellation_slot(
        signal.slot(), [&result](const std::error_code ec, std::size_t) -> void { result = ec; }));
    context.poll();
    signal.emit(asio::cancellation_type::none);
    asio::write(*a, bytes_of("z"));
    context.run();

    THEN("the read carries on and completes")
    {
      CHECK_FALSE(result);
    }
  }

  WHEN("a cancellation signal is emitted after its operation already completed")
  {
    auto signal = asio::cancellation_signal{};
    auto first = std::size_t{0};
    auto more = std::array<char, 4>{};
    asio::write(*a, bytes_of("ab"));
    b->async_read_some(
      asio::buffer(more),
      asio::bind_cancellation_slot(
        signal.slot(), [&first](std::error_code, const std::size_t bytes) -> void { first = bytes; }));
    context.run();
    context.restart();
    auto second = std::error_code{};
    b->async_read_some(asio::buffer(more), [&second](const std::error_code ec, std::size_t) -> void { second = ec; });
    context.poll();
    signal.emit(asio::cancellation_type::terminal);
    asio::write(*a, bytes_of("c"));
    context.run();

    THEN("the late signal leaves the next operation alone")
    {
      CHECK(first == 2);
      CHECK_FALSE(second);
    }
  }

  WHEN("empty buffers are read and written asynchronously")
  {
    auto results = std::vector<std::size_t>{};
    a->async_write_some(
      asio::const_buffer{}, [&results](std::error_code, const std::size_t n) -> void { results.push_back(n); });
    a->async_read_some(
      asio::mutable_buffer{}, [&results](std::error_code, const std::size_t n) -> void { results.push_back(n); });
    context.run();

    THEN("both complete at once with nothing transferred")
    {
      CHECK(results == std::vector<std::size_t>{0, 0});
    }
  }
}

SCENARIO("a severed memory_io link fails everything on both ends", "[net][memory_io]")
{
  auto context = asio::io_context{};
  auto [a, b] = arude::net::memory_io::make_pair(context.get_executor(), 4);

  GIVEN("a read and a write waiting on one end")
  {
    auto read_result = std::error_code{};
    auto write_result = std::error_code{};
    auto more = std::array<char, 4>{};
    const auto text = std::string{"overflowing"};
    // The pipe from a to b is now full, and the one from b to a empty.
    std::ignore = a->write_some(asio::buffer(text));
    a->async_read_some(
      asio::buffer(more), [&read_result](const std::error_code ec, std::size_t) -> void { read_result = ec; });
    a->async_write_some(
      asio::buffer(text), [&write_result](const std::error_code ec, std::size_t) -> void { write_result = ec; });
    context.poll();

    WHEN("the link is severed")
    {
      a->sever();
      context.run();

      THEN("both fail with connection_reset, as does anything later, and both ends stay open")
      {
        CHECK(read_result == asio::error::connection_reset);
        CHECK(write_result == asio::error::connection_reset);
        auto ec = std::error_code{};
        CHECK(b->read_some(asio::buffer(more), ec) == 0);
        CHECK(ec == asio::error::connection_reset);
        CHECK(b->write_some(bytes_of("x"), ec) == 0);
        CHECK(ec == asio::error::connection_reset);
        CHECK(a->is_open());
        CHECK(b->is_open());
      }
    }
  }
}

SCENARIO("memory_io ends may run on different executors", "[net][memory_io]")
{
  auto first = asio::io_context{};
  auto second = asio::io_context{};
  auto [a, b] = arude::net::memory_io::make_pair(first.get_executor(), second.get_executor());

  WHEN("each end reads on its own context")
  {
    auto on_first = false;
    auto on_second = false;
    auto buffer_a = std::array<char, 1>{};
    auto buffer_b = std::array<char, 1>{};
    a->async_read_some(asio::buffer(buffer_a), [&on_first](std::error_code, std::size_t) -> void { on_first = true; });
    b->async_read_some(
      asio::buffer(buffer_b), [&on_second](std::error_code, std::size_t) -> void { on_second = true; });
    asio::write(*a, bytes_of("x"));
    asio::write(*b, bytes_of("y"));

    THEN("each completion runs on its own end's context")
    {
      first.run();
      CHECK(on_first);
      CHECK_FALSE(on_second);
      second.run();
      CHECK(on_second);
      CHECK(buffer_a.front() == 'y');
      CHECK(buffer_b.front() == 'x');
    }
  }
}

SCENARIO("destroying a context destroys the handlers waiting on a memory_io", "[net][memory_io]")
{
  auto token = std::make_shared<int>(0);
  const auto watch = std::weak_ptr<int>{token};
  auto ends = std::optional<arude::net::memory_io::pair_t>{};

  GIVEN("a read waiting with a handler that owns something")
  {
    {
      auto context = asio::io_context{};
      ends = arude::net::memory_io::make_pair(context.get_executor());
      auto more = std::array<char, 1>{};
      ends->first->async_read_some(
        asio::buffer(more), [token = std::move(token)](std::error_code, std::size_t) -> void {});
      context.poll();
      REQUIRE_FALSE(watch.expired());

      WHEN("the context is destroyed without running it")
      {
      }
    }

    THEN("the handler, and what it owned, are gone, though the ends remain")
    {
      CHECK(watch.expired());
      CHECK(ends->first->is_open());
    }
  }
}

SCENARIO("a waiting memory_io write learns what became of its reader", "[net][memory_io]")
{
  auto context = asio::io_context{};
  auto [a, b] = arude::net::memory_io::make_pair(context.get_executor(), 4);
  const auto text = std::string{"overflowing"};
  // The pipe from a to b is now full.
  std::ignore = a->write_some(asio::buffer(text));

  WHEN("a write waits and the reader closes")
  {
    auto result = std::error_code{};
    a->async_write_some(asio::buffer(text), [&result](const std::error_code ec, std::size_t) -> void { result = ec; });
    context.poll();
    b->close();
    context.run();

    THEN("it fails with broken_pipe")
    {
      CHECK(result == asio::error::broken_pipe);
    }
  }

  WHEN("a write waits and is cancelled through its slot")
  {
    auto signal = asio::cancellation_signal{};
    auto result = std::error_code{};
    a->async_write_some(
      asio::buffer(text),
      asio::bind_cancellation_slot(
        signal.slot(), [&result](const std::error_code ec, std::size_t) -> void { result = ec; }));
    context.poll();
    signal.emit(asio::cancellation_type::terminal);
    context.run();

    THEN("it ends with operation_aborted")
    {
      CHECK(result == asio::error::operation_aborted);
    }
  }

  WHEN("a write starts after its own end was closed")
  {
    a->close();
    auto result = std::error_code{};
    a->async_write_some(asio::buffer(text), [&result](const std::error_code ec, std::size_t) -> void { result = ec; });
    context.run();

    THEN("it fails with bad_descriptor")
    {
      CHECK(result == asio::error::bad_descriptor);
    }
  }
}

SCENARIO("destroying a context destroys a waiting memory_io write too", "[net][memory_io]")
{
  auto token = std::make_shared<int>(0);
  const auto watch = std::weak_ptr<int>{token};
  auto ends = std::optional<arude::net::memory_io::pair_t>{};
  {
    auto context = asio::io_context{};
    ends = arude::net::memory_io::make_pair(context.get_executor(), 1);
    const auto text = std::string{"ab"};
    std::ignore = ends->first->write_some(asio::buffer(text));
    ends->first->async_write_some(
      asio::buffer(text), [token = std::move(token)](std::error_code, std::size_t) -> void {});
    context.poll();
    REQUIRE_FALSE(watch.expired());
  }
  CHECK(watch.expired());
}
