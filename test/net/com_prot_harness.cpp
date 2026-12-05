///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "test/net/com_prot_harness.hpp"

#include "arude/net/com_io.hpp"
#include "arude/net/com_prot.hpp"
#include "arude/net/com_prot_types.hpp"
#include "arude/net/detail/com_frame.hpp"

#include <asio/associated_executor.hpp>
#include <asio/bind_executor.hpp>
#include <asio/buffer.hpp>
#include <asio/error.hpp>
#include <asio/io_context.hpp>
#include <asio/write.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace com_prot_test
{

namespace d = arude::net::detail;

///
///
recorder::recorder(arude::net::com_prot& prot, const std::initializer_list<arude::net::message_id_t> ids)
{
  std::ignore = prot.sigs().on_state_changed.connect(
    [this](const arude::net::com_state state) -> void
    {
      const auto lock = std::scoped_lock{mutex_};
      states_.push_back(state);
    });
  std::ignore = prot.sigs().on_connected.connect(
    [this](const bool resumed) -> void
    {
      const auto lock = std::scoped_lock{mutex_};
      connected_.push_back(resumed);
    });
  std::ignore = prot.sigs().on_closed.connect(
    [this](const arude::net::close_info& info) -> void
    {
      const auto lock = std::scoped_lock{mutex_};
      closed_.push_back(info);
    });
  std::ignore = prot.sigs().on_message_dropped.connect(
    [this](const arude::net::dropped_message& dropped) -> void
    {
      const auto lock = std::scoped_lock{mutex_};
      dropped_.push_back(dropped);
    });
  for(const auto id : ids)
  {
    prot.on_message(
      id,
      [this](arude::net::received_message message) -> void
      {
        const auto lock = std::scoped_lock{mutex_};
        messages_.push_back(std::move(message));
      });
  }
}

///
///
auto recorder::states() const -> std::vector<arude::net::com_state>
{
  const auto lock = std::scoped_lock{mutex_};
  return states_;
}

///
///
auto recorder::connected() const -> std::vector<bool>
{
  const auto lock = std::scoped_lock{mutex_};
  return connected_;
}

///
///
auto recorder::closed() const -> std::vector<arude::net::close_info>
{
  const auto lock = std::scoped_lock{mutex_};
  return closed_;
}

///
///
auto recorder::dropped() const -> std::vector<arude::net::dropped_message>
{
  const auto lock = std::scoped_lock{mutex_};
  return dropped_;
}

///
///
auto recorder::messages() const -> std::vector<arude::net::received_message>
{
  const auto lock = std::scoped_lock{mutex_};
  return messages_;
}

///
///
auto recorder::message_count() const -> std::size_t
{
  const auto lock = std::scoped_lock{mutex_};
  return messages_.size();
}

///
///
auto recorder::numbers() const -> std::vector<std::uint32_t>
{
  const auto lock = std::scoped_lock{mutex_};
  auto result = std::vector<std::uint32_t>{};
  result.reserve(messages_.size());
  for(const auto& message : messages_)
  {
    result.push_back(number_of(message.body));
  }
  return result;
}

///
///
auto run_until(
  asio::io_context& context, const std::function<bool()>& condition, const std::chrono::milliseconds timeout) -> bool
{
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while(!condition())
  {
    if(std::chrono::steady_clock::now() >= deadline)
    {
      return false;
    }
    if(context.stopped())
    {
      context.restart();
    }
    context.run_one_for(std::chrono::milliseconds{5});
  }
  return true;
}

///
///
auto wait_until(const std::function<bool()>& condition, const std::chrono::milliseconds timeout) -> bool
{
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while(!condition())
  {
    if(std::chrono::steady_clock::now() >= deadline)
    {
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  return true;
}

///
///
auto numbered(const std::uint32_t number, const std::size_t size) -> std::vector<std::byte>
{
  auto body = std::vector<std::byte>(std::max(size, std::size_t{4}));
  std::ranges::copy(d::encode_u32(number), body.begin());
  return body;
}

///
///
auto number_of(const std::span<const std::byte> body) -> std::uint32_t
{
  return body.size() < 4 ? 0xFFFFFFFF : d::decode_u32(body.first<4>());
}

///
///
auto patterned(const std::size_t size, const std::uint8_t seed) -> std::vector<std::byte>
{
  auto body = std::vector<std::byte>(size);
  auto value = seed;
  for(auto& b : body)
  {
    b = std::byte{value};
    value = static_cast<std::uint8_t>((value * 31U) + 7U);
  }
  return body;
}

///
///
cuttable_io::cuttable_io(std::unique_ptr<arude::net::com_io> inner)
  : inner_{std::move(inner)}
{
}

///
///
cuttable_io::~cuttable_io() noexcept = default;

///
///
auto cuttable_io::cut() -> void
{
  *cut_ = true;
  inner_->cancel();
}

///
///
auto cuttable_io::do_get_executor() const -> executor_type
{
  return inner_->get_executor();
}

///
///
auto cuttable_io::do_is_open() const -> bool
{
  return !closed_;
}

///
///
auto cuttable_io::do_description() const -> std::string
{
  return "cuttable " + inner_->description();
}

///
///
auto cuttable_io::do_read_some(const mutable_buffers_t& buffers, std::error_code& ec) -> std::size_t
{
  if(*cut_)
  {
    ec = asio::error::connection_reset;
    return 0;
  }
  return inner_->read_some(buffers, ec);
}

///
///
auto cuttable_io::do_write_some(const const_buffers_t& buffers, std::error_code& ec) -> std::size_t
{
  if(*cut_)
  {
    ec = asio::error::connection_reset;
    return 0;
  }
  return inner_->write_some(buffers, ec);
}

///
///
auto cuttable_io::do_async_read_some(const mutable_buffers_t& buffers, completion_handler_t handler) -> void
{
  inner_->async_read_some(buffers, guarded(std::move(handler)));
}

///
///
auto cuttable_io::do_async_write_some(const const_buffers_t& buffers, completion_handler_t handler) -> void
{
  inner_->async_write_some(buffers, guarded(std::move(handler)));
}

///
///
auto cuttable_io::do_cancel() -> void
{
  inner_->cancel();
}

///
///
auto cuttable_io::do_close() -> void
{
  // Closing a cut side does not reach the far end: the cable is gone.
  closed_ = true;
  if(!*cut_)
  {
    inner_->close();
  }
}

///
///
auto cuttable_io::guarded(completion_handler_t handler) -> completion_handler_t
{
  // The wrapped transport is kept alive by the handler too, so a completion
  // arriving after this object is gone still has somewhere to come from.
  const auto executor = asio::get_associated_executor(handler, inner_->get_executor());
  return asio::bind_executor(
    executor,
    [cut = cut_, inner = inner_, handler = std::move(handler)](
      const std::error_code ec, const std::size_t bytes) mutable -> void
    {
      if(*cut)
      {
        std::move(handler)(asio::error::connection_reset, 0);
        return;
      }
      std::move(handler)(ec, bytes);
    });
}

///
///
raw_peer::raw_peer(arude::net::com_io& io)
  : io_{&io}
{
}

///
///
auto raw_peer::read_frame() -> std::optional<raw_frame>
{
  const auto fill = [this](const std::size_t wanted) -> bool
  {
    while(buffer_.size() < wanted)
    {
      auto chunk = std::array<std::byte, 4096>{};
      auto ec = std::error_code{};
      const auto bytes = io_->read_some(asio::buffer(chunk), ec);
      if(ec)
      {
        return false;
      }
      buffer_.insert(buffer_.end(), chunk.begin(), std::next(chunk.begin(), static_cast<std::ptrdiff_t>(bytes)));
    }
    return true;
  };
  if(!fill(d::header_size))
  {
    return std::nullopt;
  }
  const auto header = d::decode_header(std::span{buffer_}.first<d::header_size>());
  if(!header || !fill(header->length))
  {
    return std::nullopt;
  }
  auto frame = raw_frame{
    .header = *header,
    .payload =
      std::vector<std::byte>(std::next(buffer_.begin(), d::header_size), std::next(buffer_.begin(), header->length))};
  buffer_.erase(buffer_.begin(), std::next(buffer_.begin(), header->length));
  return frame;
}

///
///
auto raw_peer::read_control(const d::control_type type) -> std::optional<raw_frame>
{
  while(auto frame = read_frame())
  {
    if(frame->header.control && frame->header.id == static_cast<std::uint16_t>(type))
    {
      return frame;
    }
  }
  return std::nullopt;
}

///
///
auto raw_peer::write(const std::span<const std::byte> bytes) -> void
{
  asio::write(*io_, asio::buffer(bytes));
}

///
///
auto raw_peer::write_data(d::frame_header header, const std::span<const std::byte> payload) -> void
{
  header.length = static_cast<std::uint16_t>(d::header_size + payload.size());
  const auto encoded = d::encode_header(header);
  write(encoded);
  write(payload);
}

///
///
auto raw_peer::accept_client(const std::uint32_t capabilities) -> std::optional<d::hello_frame>
{
  const auto frame = read_control(d::control_type::hello);
  if(!frame)
  {
    return std::nullopt;
  }
  auto hello = d::parse_hello(frame->payload);
  write(
    d::encode_frame(
      d::hello_ack_frame{
        .capabilities = capabilities,
        .max_frame = static_cast<std::uint16_t>(d::max_frame_size),
        .max_message = 1U << 20U,
        .keepalive_ms = 0}));
  return hello;
}

///
///
auto raw_peer::connect_to_host(const std::uint8_t version) -> std::optional<d::hello_ack_frame>
{
  write(
    d::encode_frame(
      d::hello_frame{
        .version = version, .max_frame = static_cast<std::uint16_t>(d::max_frame_size), .max_message = 1U << 20U}));
  const auto frame = read_control(d::control_type::hello_ack);
  if(!frame)
  {
    return std::nullopt;
  }
  return d::parse_hello_ack(frame->payload);
}

} // namespace com_prot_test
