///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/exception.hpp"
#include "arude/net/buffer_list.hpp"
#include "arude/noncopyable.hpp"

#include <asio/any_completion_handler.hpp>
#include <asio/any_io_executor.hpp>
#include <asio/async_result.hpp>
#include <asio/buffer.hpp>
#include <asio/default_completion_token.hpp>

#include <cstddef>
#include <format>
#include <source_location>
#include <string>
#include <system_error>
#include <utility>

namespace arude::net
{

///
/// A reliable, ordered byte stream to one peer: the transport under com_prot.
///
/// Every transport offers both a blocking and an asynchronous interface, so a
/// one-shot tool can read and write without running an event loop, and a
/// long-running service can drive many links from one. The asynchronous half
/// meets Asio's AsyncReadStream and AsyncWriteStream requirements, and the
/// blocking half its SyncReadStream and SyncWriteStream, so asio::read,
/// asio::async_write, coroutines, timers and per-operation cancellation all work
/// on any com_io without knowing what is underneath.
///
/// The operations are templates that flatten their buffer sequence into a
/// buffer_list and call a private virtual, so a transport is an ordinary class
/// with its definitions in a .cpp: TCP and local sockets, an in-memory pair, or
/// a serial line or USB pipe later.
///
/// As with an Asio socket, at most one read and one write may be outstanding at
/// a time, and the two halves are not to be mixed on one direction at once.
/// The object is not otherwise thread-safe.
///
/// Errors are reported as std::error_code, using Asio's codes, so that
/// asio::error::eof means the peer closed its end and asio::error::operation_aborted
/// means cancel() or close() ended the operation.
///
class com_io : public noncopyable
{
public: // Typedefs
  ///
  /// Executor the asynchronous operations complete on by default.
  ///
  // NOLINTNEXTLINE(readability-identifier-naming): Asio's stream requirements spell it this way.
  using executor_type = asio::any_io_executor;

  ///
  /// Type-erased completion handler every asynchronous operation ends with.
  ///
  using completion_handler_t = asio::any_completion_handler<void(std::error_code, std::size_t)>;

  ///
  /// Buffers to write, flattened to cross a virtual function.
  ///
  using const_buffers_t = buffer_list<asio::const_buffer>;

  ///
  /// Buffers to read into, flattened to cross a virtual function.
  ///
  using mutable_buffers_t = buffer_list<asio::mutable_buffer>;

public: // Structors
  ///
  /// Virtual dtor, since transports are owned and deleted through this base.
  /// Closes nothing itself: a transport closes in its own dtor.
  ///
  virtual ~com_io() noexcept;

  com_io(const com_io&) = delete;
  com_io(com_io&&) = delete;

public: // Operators
  auto operator=(const com_io&) -> com_io& = delete;
  auto operator=(com_io&&) -> com_io& = delete;

public: // Methods
  ///
  /// Returns the executor asynchronous operations complete on by default.
  /// \return The executor.
  ///
  // NOLINTNEXTLINE(readability-identifier-naming): Asio's stream requirements name the accessor get_executor().
  [[nodiscard]] auto get_executor() const -> executor_type;

  ///
  /// Says whether the transport is open for reading and writing.
  /// \return True if open.
  ///
  [[nodiscard]] auto is_open() const -> bool;

  ///
  /// Describes the transport and its peer, for logs: "tcp 192.0.2.1:7000", for instance.
  /// \return Human-readable description.
  ///
  [[nodiscard]] auto description() const -> std::string;

  ///
  /// Reads at least one byte, blocking until it can.
  /// \param buffers Where to read to.
  /// \param ec Set to the error, or cleared on success; asio::error::eof once the peer has closed.
  /// \return Bytes read, 0 on error or for empty buffers.
  ///
  template<typename MutableBufferSequence>
  auto read_some(const MutableBufferSequence& buffers, std::error_code& ec) -> std::size_t;

  ///
  /// Reads at least one byte, blocking until it can.
  /// \param buffers Where to read to.
  /// \param loc Call site, reported by the exception; leave defaulted.
  /// \return Bytes read, 0 for empty buffers.
  /// \throws arude::exception<std::error_code> If the read fails, the peer having closed included.
  ///
  template<typename MutableBufferSequence>
  auto read_some(const MutableBufferSequence& buffers, std::source_location loc = std::source_location::current())
    -> std::size_t;

  ///
  /// Writes at least one byte, blocking until it can.
  /// \param buffers What to write.
  /// \param ec Set to the error, or cleared on success.
  /// \return Bytes written, 0 on error or for empty buffers.
  ///
  template<typename ConstBufferSequence>
  auto write_some(const ConstBufferSequence& buffers, std::error_code& ec) -> std::size_t;

  ///
  /// Writes at least one byte, blocking until it can.
  /// \param buffers What to write.
  /// \param loc Call site, reported by the exception; leave defaulted.
  /// \return Bytes written, 0 for empty buffers.
  /// \throws arude::exception<std::error_code> If the write fails.
  ///
  template<typename ConstBufferSequence>
  auto write_some(const ConstBufferSequence& buffers, std::source_location loc = std::source_location::current())
    -> std::size_t;

  ///
  /// Starts reading at least one byte.
  /// The buffers must stay valid until the operation completes. It completes
  /// through the token's associated executor, falling back to get_executor(),
  /// and never from inside this call. A cancellation slot bound to the token is
  /// honoured.
  ///
  /// \param buffers Where to read to.
  /// \param token Completion token for void(std::error_code, std::size_t).
  /// \return Whatever the token makes of the operation.
  ///
  template<
    typename MutableBufferSequence,
    asio::completion_token_for<void(std::error_code, std::size_t)> Token =
      asio::default_completion_token_t<executor_type>>
  auto async_read_some(const MutableBufferSequence& buffers, Token&& token = Token{});

  ///
  /// Starts writing at least one byte.
  /// Otherwise as async_read_some(); asio::async_write() writes all of them.
  ///
  /// \param buffers What to write.
  /// \param token Completion token for void(std::error_code, std::size_t).
  /// \return Whatever the token makes of the operation.
  ///
  template<
    typename ConstBufferSequence,
    asio::completion_token_for<void(std::error_code, std::size_t)> Token =
      asio::default_completion_token_t<executor_type>>
  auto async_write_some(const ConstBufferSequence& buffers, Token&& token = Token{});

  ///
  /// Ends the outstanding asynchronous operations with asio::error::operation_aborted.
  /// The transport stays open. A blocking operation is not interrupted; close() does that.
  ///
  auto cancel() -> void;

  ///
  /// Closes the transport.
  /// Outstanding operations end with asio::error::operation_aborted, and the
  /// peer sees the end of the stream. Closing twice does nothing.
  ///
  auto close() -> void;

protected: // Structors
  ///
  /// Default ctor, for the transports deriving from this.
  /// Declared because deleting the copy and move ctors above would otherwise
  /// leave no default one.
  ///
  com_io() = default;

private: // Virtuals
  ///
  /// \see com_io::get_executor
  ///
  [[nodiscard]] virtual auto do_get_executor() const -> executor_type = 0;

  ///
  /// \see com_io::is_open
  ///
  [[nodiscard]] virtual auto do_is_open() const -> bool = 0;

  ///
  /// \see com_io::description
  ///
  [[nodiscard]] virtual auto do_description() const -> std::string = 0;

  ///
  /// \see com_io::read_some
  ///
  virtual auto do_read_some(const mutable_buffers_t& buffers, std::error_code& ec) -> std::size_t = 0;

  ///
  /// \see com_io::write_some
  ///
  virtual auto do_write_some(const const_buffers_t& buffers, std::error_code& ec) -> std::size_t = 0;

  ///
  /// Starts the read; the handler must not be called from inside this call.
  /// \see com_io::async_read_some
  ///
  virtual auto do_async_read_some(const mutable_buffers_t& buffers, completion_handler_t handler) -> void = 0;

  ///
  /// Starts the write; the handler must not be called from inside this call.
  /// \see com_io::async_write_some
  ///
  virtual auto do_async_write_some(const const_buffers_t& buffers, completion_handler_t handler) -> void = 0;

  ///
  /// \see com_io::cancel
  ///
  virtual auto do_cancel() -> void = 0;

  ///
  /// \see com_io::close
  ///
  virtual auto do_close() -> void = 0;
};

///
///
template<typename MutableBufferSequence>
auto com_io::read_some(const MutableBufferSequence& buffers, std::error_code& ec) -> std::size_t
{
  return do_read_some(mutable_buffers_t{buffers}, ec);
}

///
///
template<typename MutableBufferSequence>
auto com_io::read_some(const MutableBufferSequence& buffers, const std::source_location loc) -> std::size_t
{
  auto ec = std::error_code{};
  const auto bytes = read_some(buffers, ec);
  if(ec)
  {
    throw exception<std::error_code>{
      std::format("com_io: reading from {} failed: {}", description(), ec.message()), ec, loc};
  }
  return bytes;
}

///
///
template<typename ConstBufferSequence>
auto com_io::write_some(const ConstBufferSequence& buffers, std::error_code& ec) -> std::size_t
{
  return do_write_some(const_buffers_t{buffers}, ec);
}

///
///
template<typename ConstBufferSequence>
auto com_io::write_some(const ConstBufferSequence& buffers, const std::source_location loc) -> std::size_t
{
  auto ec = std::error_code{};
  const auto bytes = write_some(buffers, ec);
  if(ec)
  {
    throw exception<std::error_code>{
      std::format("com_io: writing to {} failed: {}", description(), ec.message()), ec, loc};
  }
  return bytes;
}

///
///
template<typename MutableBufferSequence, asio::completion_token_for<void(std::error_code, std::size_t)> Token>
// NOLINTNEXTLINE(cppcoreguidelines-missing-std-forward): async_initiate takes the token as an lvalue.
auto com_io::async_read_some(const MutableBufferSequence& buffers, Token&& token)
{
  return asio::async_initiate<Token, void(std::error_code, std::size_t)>(
    [this](completion_handler_t handler, const mutable_buffers_t& list) -> void
    { do_async_read_some(list, std::move(handler)); },
    token,
    mutable_buffers_t{buffers});
}

///
///
template<typename ConstBufferSequence, asio::completion_token_for<void(std::error_code, std::size_t)> Token>
// NOLINTNEXTLINE(cppcoreguidelines-missing-std-forward): async_initiate takes the token as an lvalue.
auto com_io::async_write_some(const ConstBufferSequence& buffers, Token&& token)
{
  return asio::async_initiate<Token, void(std::error_code, std::size_t)>(
    [this](completion_handler_t handler, const const_buffers_t& list) -> void
    { do_async_write_some(list, std::move(handler)); },
    token,
    const_buffers_t{buffers});
}

} // namespace arude::net
