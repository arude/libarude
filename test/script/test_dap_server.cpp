///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::script::dap_server, with clients on real loopback sockets.
///

#include "arude/script/context.hpp"
#include "arude/script/debug/dap_server.hpp"
#include "arude/script/engine.hpp"
#include "arude/script/script_error.hpp"

#include <asio/buffer.hpp>
#include <asio/completion_condition.hpp>
#include <asio/connect.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/address_v4.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/read.hpp>
#include <asio/read_until.hpp>
#include <asio/write.hpp>
#include <catch2/catch_test_macros.hpp>
#include <json/reader.h>
#include <json/value.h>
#include <json/writer.h>

#include <charconv>
#include <chrono> // IWYU pragma: keep; the literals, through a using-directive the check does not follow.
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <format>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

namespace
{

using namespace std::chrono_literals;

///
/// How long a test waits for what should come at once.
///
inline constexpr auto patience = 10s;

///
/// \param text JSON text.
/// \return Its value; null if it does not parse.
///
auto parse(const std::string_view text) -> Json::Value
{
  const auto builder = Json::CharReaderBuilder{};
  const auto reader = std::unique_ptr<Json::CharReader>{builder.newCharReader()};
  auto value = Json::Value{};
  auto errors = std::string{};
  if(!reader->parse(text.data(), text.data() + text.size(), &value, &errors))
  {
    return Json::Value{};
  }
  return value;
}

///
/// A debugger client on a socket, as VS Code would be. Every wait is bounded,
/// so a test that goes wrong fails rather than hangs.
///
class tcp_client final
{
public: // Structors / Operators
  ///
  /// Ctor. Connects to the server.
  /// \param port Its port, on the loopback interface.
  ///
  explicit tcp_client(std::uint16_t port);

public: // Methods
  ///
  /// Sends bytes as they are, framing and all.
  /// \param bytes The bytes.
  ///
  auto send_raw(std::string_view bytes) -> void;

  ///
  /// Sends a request, framed.
  /// \param command Its command.
  /// \param arguments Its arguments.
  /// \return Its seq.
  ///
  auto send(std::string_view command, const Json::Value& arguments = Json::Value{Json::objectValue}) -> int;

  ///
  /// Sends a request and waits for its response, keeping the events that
  /// come meanwhile.
  /// \param command Its command.
  /// \param arguments Its arguments.
  /// \return The response; null if none came.
  ///
  auto request(std::string_view command, const Json::Value& arguments = Json::Value{Json::objectValue}) -> Json::Value;

  ///
  /// Waits for an event, skipping the others.
  /// \param name The event.
  /// \return It; null if it did not come.
  ///
  auto event(std::string_view name) -> Json::Value;

  ///
  /// \return The next message; none if the server closed the connection,
  ///         or nothing came in time.
  ///
  auto next() -> std::optional<Json::Value>;

private: // Methods
  ///
  /// Runs the reads under way until done is set, or patience runs out.
  /// \param done Set by the read's handler.
  /// \return Whether it was set.
  ///
  auto finish(const bool& done) -> bool;

private: // Variables
  asio::io_context io_;
  asio::ip::tcp::socket socket_{io_};
  std::string input_;
  std::deque<Json::Value> events_;
  int sequence_ = 0;
};

///
///
tcp_client::tcp_client(const std::uint16_t port)
{
  socket_.connect(asio::ip::tcp::endpoint{asio::ip::address_v4::loopback(), port});
}

///
///
auto tcp_client::send_raw(const std::string_view bytes) -> void
{
  asio::write(socket_, asio::buffer(bytes));
}

///
///
auto tcp_client::send(const std::string_view command, const Json::Value& arguments) -> int
{
  auto message = Json::Value{Json::objectValue};
  message["seq"] = ++sequence_;
  message["type"] = "request";
  message["command"] = std::string{command};
  message["arguments"] = arguments;
  const auto body = Json::writeString(Json::StreamWriterBuilder{}, message);
  send_raw(std::format("Content-Length: {}\r\n\r\n{}", body.size(), body));
  return sequence_;
}

///
///
auto tcp_client::request(const std::string_view command, const Json::Value& arguments) -> Json::Value
{
  const auto sequence = send(command, arguments);
  while(const auto message = next())
  {
    if((*message)["type"] == "response" && (*message)["request_seq"].asInt() == sequence)
    {
      return *message;
    }
    events_.push_back(*message);
  }
  return Json::Value{};
}

///
///
auto tcp_client::event(const std::string_view name) -> Json::Value
{
  while(!events_.empty())
  {
    auto kept = std::move(events_.front());
    events_.pop_front();
    if(kept["event"].asString() == name)
    {
      return kept;
    }
  }
  while(const auto message = next())
  {
    if((*message)["event"].asString() == name)
    {
      return *message;
    }
  }
  return Json::Value{};
}

///
///
auto tcp_client::next() -> std::optional<Json::Value>
{
  auto done = false;
  auto failed = false;
  auto header = std::size_t{0};
  asio::async_read_until(
    socket_,
    asio::dynamic_buffer(input_),
    "\r\n\r\n",
    [&](const std::error_code error, const std::size_t read) -> void
    {
      done = true;
      failed = static_cast<bool>(error);
      header = read;
    });
  if(!finish(done) || failed)
  {
    return std::nullopt;
  }
  static constexpr auto field = std::string_view{"Content-Length: "};
  const auto start = input_.find(field) + field.size();
  auto length = std::size_t{0};
  std::ignore = std::from_chars(input_.data() + start, input_.data() + header, length);
  const auto total = header + length;
  if(input_.size() < total)
  {
    done = false;
    asio::async_read(
      socket_,
      asio::dynamic_buffer(input_),
      asio::transfer_exactly(total - input_.size()),
      [&](const std::error_code error, [[maybe_unused]] const std::size_t read) -> void
      {
        done = true;
        failed = static_cast<bool>(error);
      });
    if(!finish(done) || failed)
    {
      return std::nullopt;
    }
  }
  auto message = parse(std::string_view{input_}.substr(header, length));
  input_.erase(0, total);
  return message;
}

///
///
auto tcp_client::finish(const bool& done) -> bool
{
  io_.restart();
  io_.run_for(patience);
  if(done)
  {
    return true;
  }
  auto ignored = std::error_code{};
  socket_.cancel(ignored);
  io_.restart();
  io_.run();
  return false;
}

///
/// \param lua An engine.
/// \param code Code to evaluate.
/// \return What it gives, once the core thread has run it.
///
auto run_later(arude::script::engine& lua, std::string code) -> std::future<std::string>
{
  const auto promise = std::make_shared<std::promise<std::string>>();
  auto result = promise->get_future();
  lua.post(
    [promise, code = std::move(code)](arude::script::context& core) -> void
    {
      try
      {
        promise->set_value(core.evaluate(code));
      }
      catch(...)
      {
        promise->set_exception(std::current_exception());
      }
    });
  return result;
}

///
/// \param result A result to come.
/// \return It, once it comes.
///
auto wait_for(std::future<std::string>& result) -> std::string
{
  REQUIRE(result.wait_for(patience) == std::future_status::ready);
  return result.get();
}

///
/// \param client A client.
/// \return Whether the server answers its initialize, and says it is ready.
///
auto initialize(tcp_client& client) -> bool
{
  return client.request("initialize")["success"].asBool() && client.event("initialized")["event"] == "initialized";
}

} // namespace

SCENARIO("A debug server carries a session over TCP", "[script][debug][net]")
{
  GIVEN("an engine, and a server on any free port")
  {
    auto lua = arude::script::engine::start();
    auto server = arude::script::dap_server::listen(lua, 0);

    THEN("it names the port it took")
    {
      REQUIRE(server.port() != 0);
    }

    WHEN("a client attaches, pauses the engine, and a script runs")
    {
      auto client = tcp_client{server.port()};
      REQUIRE(initialize(client));
      REQUIRE(client.request("pause")["success"].asBool());
      auto result = run_later(lua, "local x = 41\nreturn x + 1");

      THEN("the script stops, the client looks at it over the socket, and it goes on when told")
      {
        REQUIRE(client.event("stopped")["body"]["reason"] == "pause");
        REQUIRE(client.request("stackTrace")["body"]["totalFrames"].asUInt() > 0);
        REQUIRE(client.request("continue")["success"].asBool());
        REQUIRE(wait_for(result) == "42");
      }
    }

    WHEN("a client sends two messages at once, and then one in pieces")
    {
      auto client = tcp_client{server.port()};
      REQUIRE(initialize(client));
      static constexpr auto threads = std::string_view{R"({"seq": 10, "type": "request", "command": "threads"})"};
      const auto message = std::format("Content-Length: {}\r\n\r\n{}", threads.size(), threads);
      client.send_raw(message + message);
      const auto first = client.next();
      const auto second = client.next();
      client.send_raw(message.substr(0, 10));
      client.send_raw(message.substr(10, 20));
      client.send_raw(message.substr(30));
      const auto third = client.next();

      THEN("each is answered")
      {
        REQUIRE(first.has_value());
        REQUIRE(second.has_value());
        REQUIRE(third.has_value());
        REQUIRE(first.value_or(Json::Value{})["body"]["threads"][0]["name"] == "Lua");
        REQUIRE(second.value_or(Json::Value{})["request_seq"] == 10);
        REQUIRE(third.value_or(Json::Value{})["request_seq"] == 10);
      }
    }

    WHEN("a client sends a header, and its body a moment later")
    {
      auto client = tcp_client{server.port()};
      REQUIRE(initialize(client));
      static constexpr auto threads = std::string_view{R"({"seq": 20, "type": "request", "command": "threads"})"};
      client.send_raw(std::format("Content-Length: {}\r\n\r\n", threads.size()));
      // Only so that the server has read the header alone; it waits either way.
      std::this_thread::sleep_for(50ms);
      client.send_raw(threads);

      THEN("the body is waited for, and answered")
      {
        REQUIRE(client.next().value_or(Json::Value{})["request_seq"] == 20);
      }
    }

    WHEN("a client leaves halfway through a message")
    {
      {
        auto leaving = tcp_client{server.port()};
        REQUIRE(initialize(leaving));
        leaving.send_raw("Content-Length: 100\r\n\r\n{");
      }
      auto client = tcp_client{server.port()};

      THEN("the next client is served")
      {
        REQUIRE(initialize(client));
      }
    }

    WHEN("a second client connects while the first is attached")
    {
      auto first = tcp_client{server.port()};
      REQUIRE(initialize(first));
      auto second = tcp_client{server.port()};
      REQUIRE(initialize(second));

      THEN("the second takes the first's place")
      {
        REQUIRE_FALSE(first.next().has_value());
        REQUIRE(second.request("threads")["success"].asBool());
      }
    }

    WHEN("a client breaks the framing")
    {
      auto unframed = tcp_client{server.port()};
      unframed.send_raw("Content-Type: text\r\n\r\n{}");
      auto oversized = tcp_client{server.port()};
      oversized.send_raw("Content-Length: 999999999999\r\n\r\n");
      auto unparsed = tcp_client{server.port()};
      unparsed.send_raw("Content-Length: lots\r\n\r\n");
      auto empty = tcp_client{server.port()};
      empty.send_raw("Content-Length: \r\n\r\n");

      THEN("it is dropped, and the next client is served")
      {
        REQUIRE_FALSE(unframed.next().has_value());
        REQUIRE_FALSE(oversized.next().has_value());
        REQUIRE_FALSE(unparsed.next().has_value());
        REQUIRE_FALSE(empty.next().has_value());
        auto client = tcp_client{server.port()};
        REQUIRE(initialize(client));
      }
    }

    WHEN("another server asks for the same port")
    {
      THEN("it is refused, as a network error")
      {
        try
        {
          std::ignore = arude::script::dap_server::listen(lua, server.port());
          FAIL("a second server listened on a port that was taken");
        }
        catch(const arude::script::exception_t& error)
        {
          REQUIRE(error.data() == arude::script::script_error::network);
        }
      }
    }

    WHEN("the server is moved into a new one, and that over another")
    {
      const auto port = server.port();
      auto moved = std::move(server);
      auto other = arude::script::dap_server::listen(lua, 0);
      other = std::move(moved);
      auto client = tcp_client{port};

      THEN("the last serves on the first one's port")
      {
        REQUIRE(other.port() == port);
        REQUIRE(initialize(client));
      }
    }
  }
}

SCENARIO("A debug server that goes lets a held script go on", "[script][debug][net]")
{
  GIVEN("a script held at a pause, through a server")
  {
    auto lua = arude::script::engine::start();
    auto server = std::optional{arude::script::dap_server::listen(lua, 0)};
    auto client = tcp_client{server->port()};
    REQUIRE(initialize(client));
    REQUIRE(client.request("pause")["success"].asBool());
    auto result = run_later(lua, "return 6 * 7");
    REQUIRE(client.event("stopped")["body"]["reason"] == "pause");

    WHEN("the server is destroyed")
    {
      server.reset();

      THEN("the script goes on, and the client is disconnected")
      {
        REQUIRE(wait_for(result) == "42");
        REQUIRE_FALSE(client.next().has_value());
      }
    }
  }
}
