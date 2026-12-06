///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::net::threaded_io, with its configuration.
///
#pragma once

#include "arude/net/blocking_device.hpp"
#include "arude/net/com_io.hpp"

#include <cstddef>
#include <memory>
#include <source_location>
#include <string>
#include <system_error>

namespace arude::net::detail
{

// The state the worker threads share with the transport, defined in
// src/net/threaded_io.cpp.
class threaded_core;

} // namespace arude::net::detail

namespace arude::net
{

///
/// How a threaded_io moves bytes.
///
struct threaded_io_config final
{
  ///
  /// Bytes asked of the device per read, rounded up to a multiple of its
  /// read granularity. What a read brings beyond what the caller asked for
  /// waits for the next read.
  ///
  std::size_t read_chunk = std::size_t{16} * 1024;

  ///
  /// Most bytes handed to the device per write. A write of several buffers,
  /// as com_prot's header and body, is gathered into one up to this size, so
  /// a USB device sends one transfer rather than one per buffer.
  ///
  std::size_t write_chunk = std::size_t{16} * 1024;
};

///
/// A com_io over a blocking_device, which runs the device's blocking calls on
/// a worker thread per direction.
///
/// This is how a transport that only blocks, a USB pipe through libusb's
/// synchronous API or an FTDI chip through D2XX, carries com_prot. Each
/// direction's thread starts the first time that direction is used, and both
/// end with close(). Completions are posted to the handler's executor as a
/// socket's are; no handler runs on a worker thread.
///
/// The blocking half goes through the same threads, so that bytes a cancelled
/// read had already fetched are not lost: the next read, blocking or not,
/// gets them first.
///
/// cancel() ends a waiting read at once. A write the device has already
/// started cannot be taken back, so it ends when the device returns, and
/// reports what went out. close() and the dtor wait for the device's calls in
/// progress to return: at once for a device that honours interrupt(), else
/// within its poll interval.
///
class threaded_io final : public com_io
{
public: // Structors
  ///
  /// Takes a device.
  /// \param executor Executor operations complete on by default.
  /// \param device The device, open.
  /// \param config How bytes are moved.
  /// \param loc Call site, reported by the exception; leave defaulted.
  /// \throws arude::exception If device is null.
  ///
  threaded_io(
    executor_type executor,
    std::unique_ptr<blocking_device> device,
    const threaded_io_config& config = {},
    std::source_location loc = std::source_location::current());

  ///
  /// Closes the transport, waiting for the device's calls in progress, and
  /// releases the device.
  ///
  ~threaded_io() noexcept override;

  threaded_io(const threaded_io&) = delete;
  threaded_io(threaded_io&&) = delete;

public: // Operators
  auto operator=(const threaded_io&) -> threaded_io& = delete;
  auto operator=(threaded_io&&) -> threaded_io& = delete;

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
  std::shared_ptr<detail::threaded_core> core_;
};

} // namespace arude::net
