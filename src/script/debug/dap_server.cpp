///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "arude/script/debug/dap_server.hpp"

#include "arude/exception_report.hpp"
#include "arude/log.hpp"
#include "arude/pimpl_owner.hpp"
#include "arude/script/debug/debug_session.hpp"
#include "arude/script/script_error.hpp"

#include <asio/buffer.hpp>
#include <asio/completion_condition.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/address_v4.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/post.hpp>
#include <asio/read.hpp>
#include <asio/read_until.hpp>
#include <asio/socket_base.hpp>
#include <asio/write.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <format>
#include <memory>
#include <optional>
#include <source_location>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

namespace arude::script
{

namespace
{

///
/// The longest header a message may have. A DAP header is one line.
///
inline constexpr auto max_header = std::size_t{4096};

///
/// The longest body a message may have; a client sending more is dropped.
///
inline constexpr auto max_body = std::size_t{16} * 1024 * 1024;

///
/// One connected client: its socket, what it has sent that is not yet taken,
/// what is waiting to go to it, and its session. Touched on the network
/// thread alone.
///
struct client final
{
  asio::ip::tcp::socket socket;         ///< The connection.
  std::string input;                    ///< Read and not yet taken.
  std::deque<std::string> outbox;       ///< Framed messages waiting to be written, the first being written.
  bool writing = false;                 ///< Whether a write is under way.
  std::optional<debug_session> session; ///< Last, so it ends before the socket goes.
};

///
/// \param text Text.
/// \return It, without the spaces and tabs around it.
///
auto trimmed(std::string_view text) -> std::string_view
{
  static constexpr auto blanks = std::string_view{" \t"};
  const auto first = text.find_first_not_of(blanks);
  if(first == std::string_view::npos)
  {
    return {};
  }
  text.remove_prefix(first);
  text.remove_suffix(text.size() - text.find_last_not_of(blanks) - 1);
  return text;
}

///
/// \param left A header field's name.
/// \param right Another.
/// \return Whether they are the same name; case does not count.
///
auto same_name(const std::string_view left, const std::string_view right) -> bool
{
  return std::ranges::equal(
    left,
    right,
    [](const char one, const char other) -> bool
    { return std::tolower(static_cast<unsigned char>(one)) == std::tolower(static_cast<unsigned char>(other)); });
}

///
/// \param header A message's header, its blank line included.
/// \return The length its Content-Length field gives; none if it gives none
///         that parses.
///
auto content_length(std::string_view header) -> std::optional<std::size_t>
{
  static constexpr auto line_end = std::string_view{"\r\n"};
  while(!header.empty())
  {
    const auto end = std::min(header.find(line_end), header.size());
    const auto line = header.substr(0, end);
    header.remove_prefix(std::min(end + line_end.size(), header.size()));
    const auto colon = line.find(':');
    if(colon == std::string_view::npos || !same_name(trimmed(line.substr(0, colon)), "Content-Length"))
    {
      continue;
    }
    const auto value = trimmed(line.substr(colon + 1));
    auto length = std::size_t{0};
    if(const auto [rest, error] = std::from_chars(value.data(), value.data() + value.size(), length);
       error == std::errc{} && rest == value.data() + value.size())
    {
      return length;
    }
    return std::nullopt;
  }
  return std::nullopt;
}

///
/// \param body A message's JSON text.
/// \return The message, framed.
///
auto framed(const std::string_view body) -> std::string
{
  return std::format("Content-Length: {}\r\n\r\n{}", body.size(), body);
}

} // namespace

///
/// The listening socket, the client, and the thread that runs them.
///
class dap_server::impl_t final
{
public: // Structors / Operators
  ///
  /// Ctor. Touches no socket.
  /// \param lua The engine.
  ///
  explicit impl_t(engine& lua);

  ///
  /// Stops listening, drops the client, and joins the thread.
  ///
  ~impl_t() noexcept;

  impl_t(const impl_t&) = delete;
  impl_t(impl_t&&) = delete;
  auto operator=(const impl_t&) -> impl_t& = delete;
  auto operator=(impl_t&&) -> impl_t& = delete;

public: // Accessors
  ///
  /// \copydoc dap_server::port
  ///
  [[nodiscard]] auto port() const -> std::uint16_t;

public: // Methods
  ///
  /// Listens, and starts the thread.
  /// \param port The port; 0 for any free one.
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t With script_error::network if it cannot listen.
  ///
  auto open(std::uint16_t port, std::source_location loc) -> void;

private: // Typedefs
  using client_sptr_t = std::shared_ptr<client>;

private: // Methods
  ///
  /// Waits for the next client.
  ///
  auto accept() -> void;

  ///
  /// Takes a client in, dropping the one before it.
  /// \param socket Its connection.
  ///
  auto take(asio::ip::tcp::socket socket) -> void;

  ///
  /// Reads the header of the client's next message.
  /// \param connected The client.
  ///
  auto read_header(const client_sptr_t& connected) -> void;

  ///
  /// Reads the body of the client's message, once its header is in.
  /// \param connected The client.
  /// \param header How long the header is, its blank line included.
  /// \param length How long the body is.
  ///
  auto read_body(const client_sptr_t& connected, std::size_t header, std::size_t length) -> void;

  ///
  /// Hands a message that is in to the session, and reads the next.
  /// \param connected The client.
  /// \param header How long the header is, its blank line included.
  /// \param length How long the body is.
  ///
  auto deliver(const client_sptr_t& connected, std::size_t header, std::size_t length) -> void;

  ///
  /// Sends a message to the client, after those already waiting.
  /// \param connected The client.
  /// \param message The message, framed.
  ///
  auto write(const client_sptr_t& connected, std::string message) -> void;

  ///
  /// Writes the first message waiting, if there is one.
  /// \param connected The client.
  ///
  auto write_next(const client_sptr_t& connected) -> void;

  ///
  /// Ends a client's connection and its session.
  /// \param connected The client, which may be client_ itself.
  ///
  auto drop(const client_sptr_t& connected) -> void;

  ///
  /// Runs the network until the server stops.
  ///
  auto run() -> void;

private: // Variables
  engine* lua_ = nullptr;
  asio::io_context io_;
  asio::ip::tcp::acceptor acceptor_{io_};
  std::uint16_t port_ = 0;
  client_sptr_t client_;
  std::thread thread_;
};

///
///
dap_server::impl_t::impl_t(engine& lua)
  : lua_{&lua}
{
}

///
///
dap_server::impl_t::~impl_t() noexcept
{
  if(!thread_.joinable())
  {
    return;
  }
  try
  {
    asio::post(
      io_,
      [this] -> void
      {
        auto ignored = std::error_code{};
        acceptor_.close(ignored);
        if(client_)
        {
          drop(client_);
        }
      });
  }
  catch(...)
  {
    // Without the post the thread would run for ever; stopping the context
    // ends it at once, and the client's session with the context.
    io_.stop();
  }
  thread_.join();
}

///
///
auto dap_server::impl_t::port() const -> std::uint16_t
{
  return port_;
}

///
///
auto dap_server::impl_t::open(const std::uint16_t port, const std::source_location loc) -> void
{
  try
  {
    const auto endpoint = asio::ip::tcp::endpoint{asio::ip::address_v4::loopback(), port};
    acceptor_.open(endpoint.protocol());
#if !(defined _WIN32)
    // So that a host restarted at once can listen again while the old
    // connection lingers. Windows lets it anyway, and its SO_REUSEADDR would
    // let a second host take the port from under the first.
    acceptor_.set_option(asio::socket_base::reuse_address{true});
#endif // #if !(defined _WIN32)
    acceptor_.bind(endpoint);
    acceptor_.listen();
    port_ = acceptor_.local_endpoint().port();
  }
  catch(const std::system_error& error)
  {
    throw exception_t{
      std::format("the debug server cannot listen on port {}: {}", port, error.code().message()),
      script_error::network,
      loc};
  }
  accept();
  thread_ = std::thread{[this] -> void { run(); }};
}

///
///
auto dap_server::impl_t::accept() -> void
{
  acceptor_.async_accept(
    [this](const std::error_code error, asio::ip::tcp::socket socket) -> void
    {
      if(error == asio::error::operation_aborted || !acceptor_.is_open())
      {
        return;
      }
      if(error)
      {
        log(
          log_level::warn,
          "arude.script",
          std::format("The debug server could not accept a client: {}", error.message()));
      }
      else
      {
        take(std::move(socket));
      }
      accept();
    });
}

///
///
auto dap_server::impl_t::take(asio::ip::tcp::socket socket) -> void
{
  if(client_)
  {
    drop(client_);
  }
  auto ignored = std::error_code{};
  socket.set_option(asio::ip::tcp::no_delay{true}, ignored);
  const auto connected = std::make_shared<client>(std::move(socket));
  connected->session.emplace(
    *lua_,
    [this, weak = std::weak_ptr{connected}](const std::string& message) -> void
    {
      asio::post(
        io_,
        [this, weak, message = framed(message)] mutable -> void
        {
          if(const auto locked = weak.lock(); locked && locked == client_)
          {
            write(locked, std::move(message));
          }
        });
    });
  client_ = connected;
  read_header(connected);
}

// Each handler starts the next read or write, which returns before that
// one's handler runs: a chain over time, not calls nesting.
// NOLINTBEGIN(misc-no-recursion)
///
///
auto dap_server::impl_t::read_header(const client_sptr_t& connected) -> void
{
  asio::async_read_until(
    connected->socket,
    asio::dynamic_buffer(connected->input, max_header),
    "\r\n\r\n",
    [this, connected](const std::error_code error, const std::size_t header) -> void
    {
      if(error)
      {
        drop(connected);
        return;
      }
      const auto length = content_length(std::string_view{connected->input}.substr(0, header));
      if(!length || *length > max_body)
      {
        drop(connected);
        return;
      }
      read_body(connected, header, *length);
    });
}

///
///
auto dap_server::impl_t::read_body(const client_sptr_t& connected, const std::size_t header, const std::size_t length)
  -> void
{
  const auto total = header + length;
  if(connected->input.size() >= total)
  {
    deliver(connected, header, length);
    return;
  }
  asio::async_read(
    connected->socket,
    asio::dynamic_buffer(connected->input, total),
    asio::transfer_exactly(total - connected->input.size()),
    [this, connected, header, length](const std::error_code error, [[maybe_unused]] const std::size_t read) -> void
    {
      if(error)
      {
        drop(connected);
        return;
      }
      deliver(connected, header, length);
    });
}

///
///
auto dap_server::impl_t::deliver(const client_sptr_t& connected, const std::size_t header, const std::size_t length)
  -> void
{
  const auto body = connected->input.substr(header, length);
  connected->input.erase(0, header + length);
  if(connected != client_ || !connected->session)
  {
    return;
  }
  connected->session->receive(body);
  read_header(connected);
}

///
///
auto dap_server::impl_t::write(const client_sptr_t& connected, std::string message) -> void
{
  connected->outbox.push_back(std::move(message));
  if(!connected->writing)
  {
    write_next(connected);
  }
}

///
///
auto dap_server::impl_t::write_next(const client_sptr_t& connected) -> void
{
  connected->writing = !connected->outbox.empty();
  if(!connected->writing)
  {
    return;
  }
  asio::async_write(
    connected->socket,
    asio::buffer(connected->outbox.front()),
    [this, connected](const std::error_code error, [[maybe_unused]] const std::size_t written) -> void
    {
      if(error)
      {
        drop(connected);
        return;
      }
      connected->outbox.pop_front();
      write_next(connected);
    });
}

// NOLINTEND(misc-no-recursion)

///
///
auto dap_server::impl_t::drop(const client_sptr_t& connected) -> void
{
  // The session first, so that nothing more is sent to a socket going away.
  connected->session.reset();
  auto ignored = std::error_code{};
  connected->socket.close(ignored);
  // Last: connected may be client_ itself, which this empties.
  if(client_ == connected)
  {
    client_.reset();
  }
}

///
///
auto dap_server::impl_t::run() -> void
{
  while(true)
  {
    try
    {
      io_.run();
      return;
    }
    catch(...)
    {
      // A handler threw. The context can go on from there, so it does.
      try
      {
        log(log_level::error, "arude.script", std::format("The debug server failed: {}", exception_report()));
      }
      catch(...) // NOLINT(bugprone-empty-catch): nothing left to report through; it goes on regardless.
      {
      }
    }
  }
}

///
///
dap_server::dap_server(std::unique_ptr<impl_t> impl)
  : pimpl_owner{std::move(impl)}
{
}

///
///
dap_server::~dap_server() = default;

///
///
dap_server::dap_server(dap_server&& other) noexcept = default;

///
///
auto dap_server::operator=(dap_server&& other) noexcept -> dap_server& = default;

///
///
auto dap_server::listen(engine& lua, const std::uint16_t port, const std::source_location loc) -> dap_server
{
  auto impl = std::make_unique<impl_t>(lua);
  impl->open(port, loc);
  return dap_server{std::move(impl)};
}

///
///
auto dap_server::port() const -> std::uint16_t
{
  return impl().port();
}

} // namespace arude::script
