# Blocking devices

Some transports offer only blocking calls. libusb's synchronous API, FTDI's
D2XX driver and most vendor serial libraries are examples. `arude::net::threaded_io`
carries com_prot over any of them. It runs the calls on a worker thread per
direction and offers the result as an ordinary `com_io`. A device is a small
class deriving from `arude::net::blocking_device`. It wraps the library's calls
and knows nothing of Asio, threads or handlers.

```cpp
namespace an = arude::net;

auto io = std::make_unique<an::threaded_io>(context.get_executor(), std::make_unique<usb_bulk_device>(handle));
client.connect(std::move(io));
```

## The contract

- **Every call returns within the poll interval.** A read or write that
  moves nothing returns 0 with no error, and is called again. This bound is
  what lets `threaded_io` cancel and close. It stops calling, and waits at most
  one interval for the call in progress. Around 50 ms suits most devices. A
  library call with a timeout does this by nature.
- **`interrupt()` is optional.** A device that can end a blocked call early,
  such as by signalling the event it waits on, does so there. Cancelling and
  closing then wait for nothing. It is called from any thread and must not
  block. A device without it leaves the default, which does nothing.
- **A read and a write may run at once,** on the two workers, but never two
  reads or two writes.
- **`close()` comes with no call in progress.** A library that forbids closing
  under a pending transfer is safe.
- **Errors are `std::error_code`,** preferably Asio's. Use `asio::error::eof`
  when the peer ends the stream, and `asio::error::connection_reset` when it
  vanishes, an unplugged device included. com_prot treats any error as the link
  lost. An exception from the device becomes `std::errc::io_error`, and is
  logged as an error on the `arude.net` channel, with `exception_report()`.
- **`read_granularity()` sizes the reads.** `threaded_io` asks for whole
  multiples of it. A USB device returns the endpoint's maximum packet size.

`threaded_io_config` sets how much is read and written at a time. A read that
brings more than the caller asked for keeps the rest for the next read. A
write of several buffers is gathered into one, so com_prot's header and body
go out as one USB transfer rather than two.

## libusb, synchronous

`libusb_bulk_transfer` fits the contract as it is. Its timeout is the poll
interval. A timeout that moved some bytes is still a success, so report the
bytes.

```cpp
auto usb_bulk_device::do_read_some(const std::span<std::byte> buffer, std::error_code& ec) -> std::size_t
{
  auto transferred = 0;
  const auto rc = libusb_bulk_transfer(
    handle_, in_endpoint_, reinterpret_cast<unsigned char*>(buffer.data()), static_cast<int>(buffer.size()),
    &transferred, poll_ms);
  if(rc != 0 && rc != LIBUSB_ERROR_TIMEOUT)
  {
    ec = rc == LIBUSB_ERROR_NO_DEVICE ? asio::error::connection_reset : asio::error::fault;
  }
  return static_cast<std::size_t>(transferred);
}

auto usb_bulk_device::do_read_granularity() const -> std::size_t
{
  return static_cast<std::size_t>(libusb_get_max_packet_size(libusb_get_device(handle_), in_endpoint_));
}
```

The write is the same against the OUT endpoint. `do_close()` releases the
interface and closes the handle. The synchronous API offers no way to end a
transfer early, so `do_interrupt()` stays the default.

- **Packet size.** Reads in whole packets avoid `LIBUSB_ERROR_OVERFLOW`, which
  loses the packet. `read_granularity()` gives you that.
- **Zero-length packets.** Some device firmware needs a zero-length packet
  after a transfer that is a whole number of packets long. A device that needs
  it sends one in `do_write_some()`, with a zero-length bulk transfer.
- **Raw FTDI chips.** Through libusb, every IN packet from an FTDI chip starts
  with two modem status bytes. Strip them in the device, or use libftdi or D2XX
  instead.

## FTDI D2XX

Set the driver's timeouts to the poll interval with `FT_SetTimeouts`. `FT_Read`
waits for the whole buffer, so ask `FT_GetQueueStatus` first, and read only
what is queued. When nothing is queued, wait on the driver's receive event with
the poll interval as the timeout. Set it up with `FT_SetEventNotification`.
`do_interrupt()` then signals the same event.

## Reconnecting

An unplugged device fails both directions, and the session suspends. Watch for
the device to come back, with libusb's hotplug callback or by polling. Then
hand the client a new `threaded_io`. With resume configured, it continues the
session within the grace period, and nothing is lost or delivered twice.

## libusb, asynchronous

libusb's asynchronous transfers can end early with `libusb_cancel_transfer`,
and need no thread per device, only one per libusb context to run
`libusb_handle_events`. A transport built on them implements `com_io`
directly, and posts each transfer's completion to the handler's executor.
It suits many devices at once. `threaded_io` is the simple route for a few.
