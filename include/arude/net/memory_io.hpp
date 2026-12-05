///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/net/com_io.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <system_error>
#include <utility>

namespace arude::net::detail
{

// Shared by the two ends and defined in src/net/memory_io.cpp, so that its
// mutex, buffers and pending operations stay out of every consumer.
class memory_link;

} // namespace arude::net::detail

namespace arude::net
{

///
/// One end of an in-memory byte stream: a com_io with no operating system underneath.
///
/// Made in connected pairs by make_pair(). It links two components in one
/// process without a socket, and it is the transport tests use: each direction
/// holds a bounded number of bytes, so a writer that outruns its reader is held
/// back as it would be by TCP, and sever() cuts the link the way a pulled cable
/// does.
///
/// Both ends may be used from different threads, and each end's blocking and
/// asynchronous operations may be mixed, within com_io's one-read-one-write rule.
///
class memory_io final : public com_io
{
public: // Typedefs
  ///
  /// A connected pair: what one end writes, the other reads.
  ///
  using pair_t = std::pair<std::unique_ptr<memory_io>, std::unique_ptr<memory_io>>;

public: // Constants
  ///
  /// Bytes each direction holds by default before a writer has to wait.
  ///
  static constexpr auto default_capacity = std::size_t{64} * 1024;

public: // Structors
  ///
  /// Closes this end; the peer reads what was already written, then the end of the stream.
  ///
  ~memory_io() noexcept override;

  memory_io(const memory_io&) = delete;
  memory_io(memory_io&&) = delete;

public: // Operators
  auto operator=(const memory_io&) -> memory_io& = delete;
  auto operator=(memory_io&&) -> memory_io& = delete;

public: // Methods
  ///
  /// Makes a connected pair.
  /// \param first_executor Executor of the first end.
  /// \param second_executor Executor of the second end, which may be a different one.
  /// \param capacity Bytes each direction holds before a writer has to wait; at least 1.
  /// \return The two ends.
  ///
  [[nodiscard]] static auto make_pair(
    const executor_type& first_executor, const executor_type& second_executor, std::size_t capacity = default_capacity)
    -> pair_t;

  ///
  /// Makes a connected pair whose ends share one executor.
  /// \param executor Executor of both ends.
  /// \param capacity Bytes each direction holds before a writer has to wait; at least 1.
  /// \return The two ends.
  ///
  [[nodiscard]] static auto make_pair(const executor_type& executor, std::size_t capacity = default_capacity) -> pair_t;

  ///
  /// Cuts the link abruptly, as a pulled cable or a crashed peer would.
  /// Everything in flight is lost, and every operation on either end, pending
  /// or later, fails with asio::error::connection_reset. Both ends stay open
  /// until closed.
  ///
  auto sever() -> void;

private: // Structors
  ///
  /// Makes one end of a link; make_pair() is the way in.
  /// \param executor Executor of this end.
  /// \param link The state both ends share.
  /// \param side 0 or 1, which end of the link this is.
  ///
  memory_io(executor_type executor, std::shared_ptr<detail::memory_link> link, std::size_t side);

private: // Overrides
  [[nodiscard]] auto do_get_executor() const -> executor_type override;
  [[nodiscard]] auto do_is_open() const -> bool override;
  [[nodiscard]] auto do_description() const -> std::string override;
  auto do_read_some(const mutable_buffers_t& buffers, std::error_code& ec) -> std::size_t override;
  auto do_write_some(const const_buffers_t& buffers, std::error_code& ec) -> std::size_t override;
  auto do_async_read_some(const mutable_buffers_t& buffers, completion_handler_t handler) -> void override;
  auto do_async_write_some(const const_buffers_t& buffers, completion_handler_t handler) -> void override;
  auto do_cancel() -> void override;
  auto do_close() -> void override;

private: // Variables
  executor_type executor_;
  std::shared_ptr<detail::memory_link> link_;
  std::size_t side_ = 0;
};

} // namespace arude::net
