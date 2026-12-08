///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/noncopyable.hpp"

#include <cstddef>
#include <span>
#include <string>
#include <system_error>

namespace arude::net
{

///
/// A byte stream to one peer that offers only blocking calls: what a USB bulk
/// pipe through libusb's synchronous API, an FTDI chip through its D2XX
/// driver, or a vendor's serial library gives.
///
/// threaded_io turns one into a com_io, so that com_prot runs over it as over
/// a socket. A device is a small class wrapping the library's calls; it knows
/// nothing of Asio, threads or handlers.
///
/// Every read and write returns within a bounded time, the device's poll
/// interval, even when nothing moves: it returns 0 with no error to say so,
/// and is called again. A library call with a timeout, as libusb_bulk_transfer
/// and FT_Read have, does this by nature; around 50 ms is a good interval. That
/// bound is what lets threaded_io cancel and close: it stops calling, and waits
/// at most one interval for the call in progress. A device that can end a
/// blocked call early says so in interrupt(), and then waits for nothing.
///
/// threaded_io calls a read and a write at the same time, from two threads,
/// but never two reads or two writes at once. interrupt() comes from any
/// thread at any time. close() comes only once neither a read nor a write is
/// in progress, so a library that forbids closing under a pending transfer, as
/// libusb does, is safe.
///
/// Errors are std::error_code, preferably Asio's codes: asio::error::eof for
/// a peer that ended the stream, and asio::error::connection_reset for one
/// that vanished, an unplugged device included. com_prot treats any error as
/// the link lost. An exception thrown by a call is logged as an error, and the
/// call fails with std::errc::io_error.
///
class blocking_device : public noncopyable
{
public: // Structors
  ///
  /// Virtual dtor, since devices are owned and deleted through this base.
  /// Releases the device if close() was not called.
  ///
  virtual ~blocking_device() noexcept;

  blocking_device(const blocking_device&) = delete;
  blocking_device(blocking_device&&) = delete;

public: // Operators
  auto operator=(const blocking_device&) -> blocking_device& = delete;
  auto operator=(blocking_device&&) -> blocking_device& = delete;

public: // Methods
  ///
  /// Describes the device, for logs: "usb 0403:6001 bus 1 port 4", for instance.
  /// \return Human-readable description.
  ///
  [[nodiscard]] auto description() const -> std::string;

  ///
  /// Returns the size reads are asked for in multiples of.
  /// A USB bulk endpoint reports its maximum packet size, so that a packet
  /// never arrives into a buffer too small for it, which libusb reports as an
  /// overflow and loses the packet.
  /// \return Granularity in bytes, at least 1.
  ///
  [[nodiscard]] auto read_granularity() const -> std::size_t;

  ///
  /// Reads what has arrived, blocking for at most the poll interval.
  /// \param buffer Where to read to; never empty.
  /// \param ec Set to the error, or cleared.
  /// \return Bytes read; 0 with no error if nothing arrived in time or the call was interrupted.
  ///
  auto read_some(std::span<std::byte> buffer, std::error_code& ec) -> std::size_t;

  ///
  /// Writes what it can, blocking for at most the poll interval.
  /// \param buffer What to write; never empty.
  /// \param ec Set to the error, or cleared.
  /// \return Bytes written, which may be fewer than asked; 0 with no error if
  ///         nothing went in time or the call was interrupted.
  ///
  auto write_some(std::span<const std::byte> buffer, std::error_code& ec) -> std::size_t;

  ///
  /// Makes a read or write in progress return soon, with what it has so far.
  /// May be called from any thread, and must not block. A call that starts
  /// after it may return early too, which is harmless. Does nothing for a
  /// device that cannot do it, whose calls then end with their poll interval.
  ///
  auto interrupt() -> void;

  ///
  /// Releases the device. Called once, with no read or write in progress.
  ///
  auto close() -> void;

protected: // Structors
  ///
  /// Default ctor, for the devices deriving from this.
  /// Declared because deleting the copy and move ctors above would otherwise
  /// leave no default one.
  ///
  blocking_device() = default;

private: // Virtuals
  ///
  /// \see blocking_device::description
  ///
  [[nodiscard]] virtual auto do_description() const -> std::string = 0;

  ///
  /// \see blocking_device::read_granularity
  /// By default 1: reads of any size.
  ///
  [[nodiscard]] virtual auto do_read_granularity() const -> std::size_t;

  ///
  /// \see blocking_device::read_some
  ///
  virtual auto do_read_some(std::span<std::byte> buffer, std::error_code& ec) -> std::size_t = 0;

  ///
  /// \see blocking_device::write_some
  ///
  virtual auto do_write_some(std::span<const std::byte> buffer, std::error_code& ec) -> std::size_t = 0;

  ///
  /// \see blocking_device::interrupt
  /// By default nothing, for a device whose calls end with their poll interval.
  ///
  virtual auto do_interrupt() -> void {}

  ///
  /// \see blocking_device::close
  ///
  virtual auto do_close() -> void = 0;
};

} // namespace arude::net
