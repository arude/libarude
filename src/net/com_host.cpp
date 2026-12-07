///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::net::com_host, and the arude::net::detail::com_host_core engine
/// behind it.
///

#include "arude/net/com_host.hpp"

#include "arude/exception.hpp"
#include "arude/log.hpp"
#include "arude/net/com_io.hpp"
#include "arude/net/com_prot.hpp"
#include "arude/net/com_prot_types.hpp"
#include "arude/net/detail/callback_gate.hpp"
#include "arude/net/detail/com_frame.hpp"

#include <asio/any_io_executor.hpp>
#include <asio/bind_executor.hpp>
#include <asio/buffer.hpp>
#include <asio/post.hpp>
#include <asio/steady_timer.hpp>
#include <asio/strand.hpp>
#include <asio/write.hpp>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <memory>
#include <mutex>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

namespace arude::net::detail
{

namespace
{

///
/// Log channel for everything com_host reports.
///
inline constexpr auto log_channel = std::string_view{"arude.net"};

///
/// Bytes held while looking for a HELLO; several times the size of one.
///
inline constexpr auto hello_buffer_size = std::size_t{512};

///
/// An accepted transport whose HELLO has not arrived yet.
///
struct pending_link final
{
  std::unique_ptr<com_io> io;
  asio::steady_timer timer;
  std::vector<std::byte> buffer = std::vector<std::byte>(hello_buffer_size);
  std::size_t filled = 0;
};

} // namespace

///
/// The engine behind a com_host.
///
/// Pending transports live on a strand over the I/O executor. The sessions
/// have a mutex of their own, so sessions() can be called from anywhere, and
/// the signals go through a strand over the handler executor and a gate that
/// the owner's dtor closes.
///
class com_host_core final : public std::enable_shared_from_this<com_host_core>
{
public: // Structors
  ///
  /// Makes an engine with no sessions.
  /// \param io_executor Executor the protocol runs on.
  /// \param handler_executor Executor handlers and signals run on.
  /// \param config Configuration.
  /// \param signals The owner's signals; valid until shutdown().
  ///
  com_host_core(
    asio::any_io_executor io_executor,
    asio::any_io_executor handler_executor,
    const com_host_config& config,
    com_host_signals& signals);

public: // Methods
  ///
  /// \see com_host::accept
  ///
  auto accept(std::unique_ptr<com_io> io) -> void;

  ///
  /// \see com_host::sessions
  ///
  [[nodiscard]] auto sessions() const -> std::vector<std::shared_ptr<com_prot>>;

  ///
  /// \see com_host::close_all
  ///
  auto close_all(close_reason reason, close_mode mode) const -> void;

  ///
  /// Stops the signals, closes every session and refuses new transports.
  ///
  auto shutdown() noexcept -> void;

private: // Methods
  auto start_pending(std::unique_ptr<com_io> io) -> void;
  auto read_hello(const std::shared_ptr<pending_link>& link) -> void;
  auto on_hello_read(const std::shared_ptr<pending_link>& link, std::error_code ec, std::size_t bytes) -> void;
  auto drop_pending(const std::shared_ptr<pending_link>& link) -> void;
  auto route(std::unique_ptr<com_io> io, const hello_frame& hello, std::span<const std::byte> rest) -> void;
  auto open_session(std::unique_ptr<com_io> io, const hello_frame& hello, std::span<const std::byte> rest) -> void;
  auto turn_away(std::unique_ptr<com_io> io, close_reason reason, std::string_view why) -> void;
  auto on_session_closed(const std::shared_ptr<com_prot>& session, const close_info& info) -> void;

private: // Variables
  asio::any_io_executor io_executor_;
  asio::any_io_executor handler_executor_;
  asio::strand<asio::any_io_executor> strand_;
  asio::strand<asio::any_io_executor> signal_strand_;
  com_host_config config_;
  com_host_signals* signals_;
  callback_gate gate_;
  std::atomic<bool> shut_down_{false};

  mutable std::mutex sessions_mutex_;
  std::vector<std::shared_ptr<com_prot>> sessions_;

  std::vector<std::shared_ptr<pending_link>> pending_;
};

///
///
com_host_core::com_host_core(
  asio::any_io_executor io_executor,
  asio::any_io_executor handler_executor,
  const com_host_config& config,
  com_host_signals& signals)
  : io_executor_{std::move(io_executor)}
  , handler_executor_{std::move(handler_executor)}
  , strand_{asio::make_strand(io_executor_)}
  , signal_strand_{asio::make_strand(handler_executor_)}
  , config_{config}
  , signals_{&signals}
{
}

///
///
auto com_host_core::accept(std::unique_ptr<com_io> io) -> void
{
  asio::post(
    strand_, [self = shared_from_this(), io = std::move(io)] mutable -> void { self->start_pending(std::move(io)); });
}

///
///
auto com_host_core::sessions() const -> std::vector<std::shared_ptr<com_prot>>
{
  const auto lock = std::scoped_lock{sessions_mutex_};
  return sessions_;
}

///
///
auto com_host_core::close_all(const close_reason reason, const close_mode mode) const -> void
{
  for(const auto& session : sessions())
  {
    session->close(reason, mode);
  }
}

///
///
auto com_host_core::shutdown() noexcept -> void
{
  shut_down_ = true;
  gate_.close();
  try
  {
    close_all(close_reason::going_away, close_mode::immediate);
    asio::post(
      strand_,
      [self = shared_from_this()] -> void
      {
        for(const auto& link : std::exchange(self->pending_, {}))
        {
          link->timer.cancel();
          link->io->close();
        }
        const auto lock = std::scoped_lock{self->sessions_mutex_};
        self->sessions_.clear();
      });
  }
  catch(...) // NOLINT(bugprone-empty-catch): a dtor has nowhere to report a failed allocation.
  {
  }
}

///
///
auto com_host_core::start_pending(std::unique_ptr<com_io> io) -> void
{
  if(shut_down_)
  {
    io->close();
    return;
  }
  const auto link =
    std::make_shared<pending_link>(pending_link{.io = std::move(io), .timer = asio::steady_timer{strand_}});
  pending_.push_back(link);
  link->timer.expires_after(config_.session.handshake_timeout);
  link->timer.async_wait(
    asio::bind_executor(
      strand_,
      [self = shared_from_this(), link](const std::error_code ec) -> void
      {
        // A timer that expired just as the HELLO arrived cannot be cancelled
        // any more: its handler is already queued and runs with no error, after
        // the transport went to its session.
        if(!ec && std::ranges::find(self->pending_, link) != self->pending_.end())
        {
          ARUDE_LOGW(log_channel, "com_host: no HELLO from {} in time", link->io->description());
          self->drop_pending(link);
        }
      }));
  read_hello(link);
}

///
///
auto com_host_core::read_hello(const std::shared_ptr<pending_link>& link) -> void
{
  link->io->async_read_some(
    asio::buffer(std::span{link->buffer}.subspan(link->filled)),
    asio::bind_executor(
      strand_,
      [self = shared_from_this(), link](const std::error_code ec, const std::size_t bytes) -> void
      { self->on_hello_read(link, ec, bytes); }));
}

///
///
auto com_host_core::on_hello_read(
  const std::shared_ptr<pending_link>& link, const std::error_code ec, const std::size_t bytes) -> void
{
  if(std::ranges::find(pending_, link) == pending_.end())
  {
    return;
  }
  if(ec)
  {
    drop_pending(link);
    return;
  }
  link->filled += bytes;
  const auto buffer = std::span{link->buffer};
  auto begin = std::size_t{0};
  while(link->filled - begin >= header_size)
  {
    // Hunt for a HELLO one byte at a time, past whatever came before it.
    const auto header = decode_header(buffer.subspan(begin).first<header_size>());
    if(!header ||
       !header->control ||
       header->id != static_cast<std::uint16_t>(control_type::hello) ||
       header->length > buffer.size())
    {
      ++begin;
      continue;
    }
    if(link->filled - begin < header->length)
    {
      break;
    }
    const auto hello = parse_hello(buffer.subspan(begin + header_size, header->length - header_size));
    if(!hello)
    {
      ++begin;
      continue;
    }
    std::erase(pending_, link);
    link->timer.cancel();
    // A client may send more right behind its HELLO, and the same read may
    // have brought it; it goes to the session with the transport.
    const auto after = begin + header->length;
    route(std::move(link->io), *hello, buffer.subspan(after, link->filled - after));
    return;
  }
  std::memmove(buffer.data(), std::next(buffer.data(), static_cast<std::ptrdiff_t>(begin)), link->filled - begin);
  link->filled -= begin;
  read_hello(link);
}

///
///
auto com_host_core::drop_pending(const std::shared_ptr<pending_link>& link) -> void
{
  std::erase(pending_, link);
  link->timer.cancel();
  link->io->close();
}

///
///
auto com_host_core::route(std::unique_ptr<com_io> io, const hello_frame& hello, const std::span<const std::byte> rest)
  -> void
{
  if(hello.version < 1)
  {
    turn_away(std::move(io), close_reason::version_unsupported, "no protocol version in common");
    return;
  }
  auto all = sessions();
  if(hello.token != session_token_t{})
  {
    const auto owner = std::ranges::find_if(
      all, [&hello](const std::shared_ptr<com_prot>& s) -> bool { return s->holds_token(hello.token); });
    if(owner != all.end())
    {
      ARUDE_LOGD(log_channel, "com_host: {} resumes a session", io->description());
      (*owner)->adopt(std::move(io), hello, rest);
      return;
    }
  }
  if(config_.max_sessions != 0 && all.size() >= config_.max_sessions)
  {
    const auto suspended = std::ranges::find_if(
      all, [](const std::shared_ptr<com_prot>& s) -> bool { return s->state() == com_state::suspended; });
    if(suspended == all.end())
    {
      turn_away(std::move(io), close_reason::going_away, "too many sessions");
      return;
    }
    ARUDE_LOGI(log_channel, "com_host: a new client replaces a suspended session");
    (*suspended)->close(close_reason::going_away, close_mode::immediate);
  }
  open_session(std::move(io), hello, rest);
}

///
///
auto com_host_core::open_session(
  std::unique_ptr<com_io> io, const hello_frame& hello, const std::span<const std::byte> rest) -> void
{
  auto session = std::make_shared<com_prot>(io_executor_, handler_executor_, config_.session);
  std::ignore = session->sigs().on_closed.connect(
    [weak_core = weak_from_this(), weak_session = std::weak_ptr<com_prot>{session}](const close_info& info) -> void
    {
      const auto core = weak_core.lock();
      const auto closed = weak_session.lock();
      if(core && closed)
      {
        core->on_session_closed(closed, info);
      }
    });
  {
    const auto lock = std::scoped_lock{sessions_mutex_};
    sessions_.push_back(session);
  }
  ARUDE_LOGD(log_channel, "com_host: {} opens a session", io->description());
  // The application's handlers go in before the session can deliver anything:
  // the HELLO is only answered once the signal has run.
  asio::post(
    signal_strand_,
    [self = shared_from_this(),
     session = std::move(session),
     io = std::move(io),
     hello,
     rest = std::vector<std::byte>{rest.begin(), rest.end()}] mutable -> void
    {
      self->gate_.run([&self, &session] -> void { self->signals_->on_session_opened(session); }, "com_host");
      if(self->shut_down_)
      {
        io->close();
        return;
      }
      session->adopt(std::move(io), hello, rest);
    });
}

///
///
auto com_host_core::turn_away(std::unique_ptr<com_io> io, const close_reason reason, const std::string_view why) -> void
{
  ARUDE_LOGI(log_channel, "com_host: turned {} away: {}", io->description(), why);
  const auto shared_io = std::shared_ptr<com_io>{std::move(io)};
  const auto frame = std::make_shared<std::vector<std::byte>>(
    encode_frame(close_frame{.reason = static_cast<std::uint8_t>(reason), .text = std::string{why}}, 0));
  asio::async_write(
    *shared_io,
    asio::buffer(*frame),
    asio::bind_executor(strand_, [shared_io, frame](std::error_code, std::size_t) -> void { shared_io->close(); }));
}

///
///
auto com_host_core::on_session_closed(const std::shared_ptr<com_prot>& session, const close_info& info) -> void
{
  {
    const auto lock = std::scoped_lock{sessions_mutex_};
    std::erase(sessions_, session);
  }
  asio::post(
    signal_strand_,
    [self = shared_from_this(), session, info] -> void
    {
      self->gate_.run(
        [&self, &session, &info] -> void { self->signals_->on_session_closed(session, info); }, "com_host");
    });
}

} // namespace arude::net::detail

namespace arude::net
{

///
///
com_host::com_host(const executor_t& io_executor, const com_host_config& config)
  : com_host{io_executor, io_executor, config}
{
}

///
///
com_host::com_host(const executor_t& io_executor, const executor_t& handler_executor, const com_host_config& config)
  : core_{std::make_shared<detail::com_host_core>(io_executor, handler_executor, config, sigs())}
{
}

///
///
com_host::~com_host() noexcept
{
  core_->shutdown();
}

///
///
auto com_host::accept(std::unique_ptr<com_io> io, const std::source_location loc) -> void
{
  if(!io)
  {
    throw exception<>{"com_host: accept was given no transport", loc};
  }
  core_->accept(std::move(io));
}

///
///
auto com_host::sessions() const -> std::vector<std::shared_ptr<com_prot>>
{
  return core_->sessions();
}

///
///
auto com_host::close_all(const close_reason reason) -> void
{
  core_->close_all(reason, close_mode::flush);
}

} // namespace arude::net
