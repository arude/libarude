///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::net::memory_io, and the arude::net::detail::memory_link its two
/// ends share.
///

#include "arude/net/memory_io.hpp"

#include "arude/net/com_io.hpp"

#include <asio/append.hpp>
#include <asio/associated_cancellation_slot.hpp>
#include <asio/buffer.hpp>
#include <asio/cancellation_type.hpp>
#include <asio/error.hpp>
#include <asio/execution/context.hpp>
#include <asio/execution/outstanding_work.hpp>
#include <asio/execution_context.hpp>
#include <asio/post.hpp>
#include <asio/prefer.hpp>
#include <asio/query.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace arude::net::detail
{

namespace
{

///
/// A fixed-capacity ring of bytes: one direction of a link.
///
class byte_ring final
{
public: // Structors
  ///
  /// Makes an empty ring.
  /// \param capacity Bytes held at most.
  ///
  explicit byte_ring(std::size_t capacity);

public: // Methods
  ///
  /// Returns the number of bytes held.
  /// \return Bytes held.
  ///
  [[nodiscard]] auto size() const -> std::size_t;

  ///
  /// Returns the number of bytes that still fit.
  /// \return Free bytes.
  ///
  [[nodiscard]] auto space() const -> std::size_t;

  ///
  /// Copies in as much of the buffers as fits.
  /// \param buffers Bytes to copy in.
  /// \return Bytes copied.
  ///
  auto push(const com_io::const_buffers_t& buffers) -> std::size_t;

  ///
  /// Copies out as much as the buffers take.
  /// \param buffers Where to copy to.
  /// \return Bytes copied.
  ///
  auto pop(const com_io::mutable_buffers_t& buffers) -> std::size_t;

  ///
  /// Discards everything held.
  ///
  auto clear() -> void;

private: // Variables
  std::vector<std::byte> storage_;
  std::size_t head_ = 0;
  std::size_t size_ = 0;
};

///
///
byte_ring::byte_ring(const std::size_t capacity)
  : storage_(capacity)
{
}

///
///
auto byte_ring::size() const -> std::size_t
{
  return size_;
}

///
///
auto byte_ring::space() const -> std::size_t
{
  return storage_.size() - size_;
}

///
///
auto byte_ring::push(const com_io::const_buffers_t& buffers) -> std::size_t
{
  auto copied = std::size_t{0};
  for(const auto& buffer : buffers.buffers())
  {
    const auto* source = static_cast<const std::byte*>(buffer.data());
    auto remaining = buffer.size();
    while(remaining != 0 && space() != 0)
    {
      const auto tail = (head_ + size_) % storage_.size();
      const auto chunk = std::min({remaining, space(), storage_.size() - tail});
      std::memcpy(std::next(storage_.data(), static_cast<std::ptrdiff_t>(tail)), source, chunk);
      source = std::next(source, static_cast<std::ptrdiff_t>(chunk));
      remaining -= chunk;
      size_ += chunk;
      copied += chunk;
    }
    if(space() == 0)
    {
      break;
    }
  }
  return copied;
}

///
///
auto byte_ring::pop(const com_io::mutable_buffers_t& buffers) -> std::size_t
{
  auto copied = std::size_t{0};
  for(const auto& buffer : buffers.buffers())
  {
    auto* target = static_cast<std::byte*>(buffer.data());
    auto remaining = buffer.size();
    while(remaining != 0 && size_ != 0)
    {
      const auto chunk = std::min({remaining, size_, storage_.size() - head_});
      std::memcpy(target, std::next(storage_.data(), static_cast<std::ptrdiff_t>(head_)), chunk);
      target = std::next(target, static_cast<std::ptrdiff_t>(chunk));
      remaining -= chunk;
      head_ = (head_ + chunk) % storage_.size();
      size_ -= chunk;
      copied += chunk;
    }
    if(size_ == 0)
    {
      break;
    }
  }
  return copied;
}

///
///
auto byte_ring::clear() -> void
{
  head_ = 0;
  size_ = 0;
}

///
/// An asynchronous operation waiting for its pipe to move.
/// \tparam Buffers The operation's buffer list type.
///
template<typename Buffers>
struct pending_op final
{
  Buffers buffers;
  com_io::completion_handler_t handler;
  // Tracks outstanding work, so the end's io_context keeps running while the
  // operation waits, as it would for a socket.
  com_io::executor_type executor;
  // The context the operation belongs to, so that its shutdown can drop it.
  asio::execution_context* context = nullptr;
  // Tells this operation apart from a later one on the same pipe, so that a
  // cancellation arriving late does not hit its successor.
  std::uint64_t serial = 0;
};

///
/// Which half of a pipe an operation is waiting on.
///
enum class op_kind : std::uint8_t
{
  read,
  write
};

///
/// Numbers links for their descriptions.
///
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): a counter, by nature mutable and shared.
auto next_link_id = std::atomic<std::uint64_t>{0};

} // namespace

class memory_link;

namespace
{

///
/// Drops the operations waiting on memory links when their execution context shuts down.
///
/// Asio requires that destroying a context destroys every handler still
/// waiting on it. A socket's waiting operations belong to the context's
/// reactor and go with it; a memory link's belong to the link, so without this
/// a handler that keeps its owner alive, as com_prot's do, would keep the link
/// alive in turn, and neither would ever be freed.
///
class memory_service final : public asio::execution_context::service
{
public: // Constants
  ///
  /// The key Asio's service registry finds this service by.
  ///
  // Asio's registry keys on a static member by this name, and constructing it cannot throw.
  // NOLINTNEXTLINE(readability-identifier-naming,fuchsia-statically-constructed-objects,cert-err58-cpp)
  static inline auto id = asio::execution_context::id{};

public: // Structors
  ///
  /// Registers with a context.
  /// \param context The context.
  ///
  explicit memory_service(asio::execution_context& context);

public: // Methods
  ///
  /// Remembers a link that has operations waiting on this context.
  /// \param link The link.
  ///
  auto add(const std::weak_ptr<memory_link>& link) -> void;

private: // Overrides
  ///
  /// Drops what every remembered link has waiting on this context.
  ///
  auto shutdown() -> void override;

private: // Variables
  std::mutex mutex_;
  std::vector<std::weak_ptr<memory_link>> links_;
};

} // namespace

///
/// The state two memory_io ends share: a pipe in each direction.
/// pipes_[s] is what side s reads and side 1 - s writes. Everything is
/// guarded by one mutex. Completions are posted, never invoked here, so no
/// handler ever runs under the lock.
///
class memory_link final : public std::enable_shared_from_this<memory_link>
{
public: // Structors
  ///
  /// Makes an open, empty link.
  /// \param capacity Bytes each direction holds.
  ///
  explicit memory_link(std::size_t capacity);

public: // Methods
  ///
  /// Returns the number that tells this link apart in descriptions.
  /// \return The link's number.
  ///
  [[nodiscard]] auto id() const -> std::uint64_t;

  ///
  /// Says whether a side is open.
  /// \param side 0 or 1.
  /// \return True if open.
  ///
  [[nodiscard]] auto is_open(std::size_t side) -> bool;

  ///
  /// \see com_io::read_some
  ///
  auto read_some(std::size_t side, const com_io::mutable_buffers_t& buffers, std::error_code& ec) -> std::size_t;

  ///
  /// \see com_io::write_some
  ///
  auto write_some(std::size_t side, const com_io::const_buffers_t& buffers, std::error_code& ec) -> std::size_t;

  ///
  /// \see com_io::async_read_some
  ///
  auto async_read_some(
    std::size_t side,
    const com_io::mutable_buffers_t& buffers,
    com_io::completion_handler_t handler,
    const com_io::executor_type& executor) -> void;

  ///
  /// \see com_io::async_write_some
  ///
  auto async_write_some(
    std::size_t side,
    const com_io::const_buffers_t& buffers,
    com_io::completion_handler_t handler,
    const com_io::executor_type& executor) -> void;

  ///
  /// \see com_io::cancel
  ///
  auto cancel(std::size_t side) -> void;

  ///
  /// \see com_io::close
  ///
  auto close(std::size_t side) -> void;

  ///
  /// \see memory_io::sever
  ///
  auto sever() -> void;

  ///
  /// Drops, without calling them, the waiting operations of one context.
  /// \param context The context shutting down.
  ///
  auto abandon(const asio::execution_context& context) -> void;

private: // Typedefs
  using pending_read_t = pending_op<com_io::mutable_buffers_t>;
  using pending_write_t = pending_op<com_io::const_buffers_t>;

  ///
  /// One direction.
  ///
  struct pipe final
  {
    byte_ring ring;
    bool writer_closed = false;
    bool reader_closed = false;
    std::optional<pending_read_t> reader;
    std::optional<pending_write_t> writer;
  };

private: // Methods
  ///
  /// Posts a completion to the handler's associated executor.
  /// \param handler The handler, consumed.
  /// \param executor Fallback executor, which also tracks the work until then.
  /// \param ec Result.
  /// \param bytes Bytes transferred.
  ///
  static auto complete(
    com_io::completion_handler_t handler, const com_io::executor_type& executor, std::error_code ec, std::size_t bytes)
    -> void;

  ///
  /// Completes a waiting operation and empties its slot.
  ///
  template<typename Op>
  static auto finish(std::optional<Op>& op, std::error_code ec, std::size_t bytes) -> void;

  ///
  /// Hooks a waiting operation to its handler's cancellation slot, if it has one.
  /// \param side The side whose operation it is.
  /// \param kind Read or write.
  /// \param serial The operation's serial.
  /// \param handler The operation's handler.
  ///
  auto hook_cancellation(std::size_t side, op_kind kind, std::uint64_t serial, com_io::completion_handler_t& handler)
    -> void;

  ///
  /// Registers this link with the service of an executor's context, once per context.
  /// The lock must be held.
  /// \param executor The executor.
  /// \return The context.
  ///
  auto register_with(const com_io::executor_type& executor) -> asio::execution_context*;

  ///
  /// Ends one waiting operation with operation_aborted, if it is still the one meant.
  ///
  auto cancel_op(std::size_t side, op_kind kind, std::uint64_t serial) -> void;

  ///
  /// Completes whatever the current state of a pipe allows, then wakes blocking callers.
  /// Called after every change. The lock must be held.
  ///
  auto settle(pipe& p) -> void;

private: // Variables
  std::mutex mutex_;
  std::condition_variable changed_;
  std::array<pipe, 2> pipes_;
  std::array<bool, 2> open_{true, true};
  bool severed_ = false;
  std::uint64_t next_serial_ = 0;
  std::uint64_t id_ = next_link_id.fetch_add(1, std::memory_order_relaxed);
  std::vector<asio::execution_context*> registered_;
};

///
///
memory_link::memory_link(const std::size_t capacity)
  : pipes_{pipe{.ring = byte_ring{capacity}}, pipe{.ring = byte_ring{capacity}}}
{
}

///
///
auto memory_link::id() const -> std::uint64_t
{
  return id_;
}

///
///
auto memory_link::is_open(const std::size_t side) -> bool
{
  const auto lock = std::scoped_lock{mutex_};
  return open_.at(side);
}

///
///
auto memory_link::read_some(const std::size_t side, const com_io::mutable_buffers_t& buffers, std::error_code& ec)
  -> std::size_t
{
  ec.clear();
  auto lock = std::unique_lock{mutex_};
  auto& p = pipes_.at(side);
  while(true)
  {
    if(!open_.at(side))
    {
      ec = asio::error::bad_descriptor;
      return 0;
    }
    if(buffers.empty())
    {
      return 0;
    }
    if(p.ring.size() != 0)
    {
      const auto bytes = p.ring.pop(buffers);
      settle(p);
      return bytes;
    }
    if(severed_)
    {
      ec = asio::error::connection_reset;
      return 0;
    }
    if(p.writer_closed)
    {
      ec = asio::error::eof;
      return 0;
    }
    changed_.wait(lock);
  }
}

///
///
auto memory_link::write_some(const std::size_t side, const com_io::const_buffers_t& buffers, std::error_code& ec)
  -> std::size_t
{
  ec.clear();
  auto lock = std::unique_lock{mutex_};
  auto& p = pipes_.at(1 - side);
  while(true)
  {
    if(!open_.at(side))
    {
      ec = asio::error::bad_descriptor;
      return 0;
    }
    if(buffers.empty())
    {
      return 0;
    }
    if(severed_)
    {
      ec = asio::error::connection_reset;
      return 0;
    }
    if(p.reader_closed)
    {
      ec = asio::error::broken_pipe;
      return 0;
    }
    if(p.ring.space() != 0)
    {
      const auto bytes = p.ring.push(buffers);
      settle(p);
      return bytes;
    }
    changed_.wait(lock);
  }
}

///
///
auto memory_link::async_read_some(
  const std::size_t side,
  const com_io::mutable_buffers_t& buffers,
  com_io::completion_handler_t handler,
  const com_io::executor_type& executor) -> void
{
  const auto lock = std::scoped_lock{mutex_};
  if(!open_.at(side))
  {
    complete(std::move(handler), executor, asio::error::bad_descriptor, 0);
    return;
  }
  if(buffers.empty())
  {
    complete(std::move(handler), executor, {}, 0);
    return;
  }
  auto& p = pipes_.at(side);
  const auto serial = ++next_serial_;
  hook_cancellation(side, op_kind::read, serial, handler);
  auto* const context = register_with(executor);
  p.reader.emplace(
    pending_read_t{
      .buffers = buffers,
      .handler = std::move(handler),
      .executor = asio::prefer(executor, asio::execution::outstanding_work_t::tracked),
      .context = context,
      .serial = serial});
  settle(p);
}

///
///
auto memory_link::async_write_some(
  const std::size_t side,
  const com_io::const_buffers_t& buffers,
  com_io::completion_handler_t handler,
  const com_io::executor_type& executor) -> void
{
  const auto lock = std::scoped_lock{mutex_};
  if(!open_.at(side))
  {
    complete(std::move(handler), executor, asio::error::bad_descriptor, 0);
    return;
  }
  if(buffers.empty())
  {
    complete(std::move(handler), executor, {}, 0);
    return;
  }
  auto& p = pipes_.at(1 - side);
  const auto serial = ++next_serial_;
  hook_cancellation(side, op_kind::write, serial, handler);
  auto* const context = register_with(executor);
  p.writer.emplace(
    pending_write_t{
      .buffers = buffers,
      .handler = std::move(handler),
      .executor = asio::prefer(executor, asio::execution::outstanding_work_t::tracked),
      .context = context,
      .serial = serial});
  settle(p);
}

///
///
auto memory_link::cancel(const std::size_t side) -> void
{
  const auto lock = std::scoped_lock{mutex_};
  finish(pipes_.at(side).reader, asio::error::operation_aborted, 0);
  finish(pipes_.at(1 - side).writer, asio::error::operation_aborted, 0);
}

///
///
auto memory_link::close(const std::size_t side) -> void
{
  const auto lock = std::scoped_lock{mutex_};
  if(!open_.at(side))
  {
    return;
  }
  open_.at(side) = false;
  auto& inbound = pipes_.at(side);
  auto& outbound = pipes_.at(1 - side);
  finish(inbound.reader, asio::error::operation_aborted, 0);
  finish(outbound.writer, asio::error::operation_aborted, 0);
  // What this side had not read yet is gone; what it wrote stays readable,
  // followed by the end of the stream.
  inbound.reader_closed = true;
  inbound.ring.clear();
  outbound.writer_closed = true;
  settle(inbound);
  settle(outbound);
}

///
///
auto memory_link::sever() -> void
{
  const auto lock = std::scoped_lock{mutex_};
  severed_ = true;
  for(auto& p : pipes_)
  {
    p.ring.clear();
    settle(p);
  }
}

///
///
auto memory_link::abandon(const asio::execution_context& context) -> void
{
  // Moved out under the lock and destroyed after it: destroying a handler may
  // destroy the end that owns it, whose dtor takes the lock again.
  auto dropped = std::vector<com_io::completion_handler_t>{};
  {
    const auto lock = std::scoped_lock{mutex_};
    // Forgotten, so that a later context at the same address registers afresh.
    std::erase(registered_, &context);
    for(auto& p : pipes_)
    {
      if(p.reader && p.reader->context == &context)
      {
        dropped.push_back(std::move(p.reader->handler));
        p.reader.reset();
      }
      if(p.writer && p.writer->context == &context)
      {
        dropped.push_back(std::move(p.writer->handler));
        p.writer.reset();
      }
    }
  }
}

///
///
auto memory_link::register_with(const com_io::executor_type& executor) -> asio::execution_context*
{
  auto& context = asio::query(executor, asio::execution::context);
  if(std::ranges::find(registered_, &context) == registered_.end())
  {
    registered_.push_back(&context);
    asio::use_service<memory_service>(context).add(weak_from_this());
  }
  return &context;
}

///
///
auto memory_link::complete(
  com_io::completion_handler_t handler,
  const com_io::executor_type& executor,
  const std::error_code ec,
  const std::size_t bytes) -> void
{
  // Posted through the handler itself rather than a lambda around it, so that
  // it runs on its own associated executor: a handler bound to a strand runs on
  // that strand, exactly as a socket's would. The executor given is only the
  // fallback.
  asio::post(executor, asio::append(std::move(handler), ec, bytes));
}

///
///
template<typename Op>
auto memory_link::finish(std::optional<Op>& op, const std::error_code ec, const std::size_t bytes) -> void
{
  if(!op)
  {
    return;
  }
  auto taken = std::move(*op);
  op.reset();
  // Not cleared when the cancellation itself is what finishes it: clearing a
  // slot from inside its own handler would destroy the handler as it runs. The
  // serial keeps a late signal from reaching a later operation instead.
  if(ec != asio::error::operation_aborted)
  {
    auto slot = asio::get_associated_cancellation_slot(taken.handler);
    if(slot.is_connected())
    {
      slot.clear();
    }
  }
  complete(std::move(taken.handler), taken.executor, ec, bytes);
}

///
///
auto memory_link::hook_cancellation(
  const std::size_t side, const op_kind kind, const std::uint64_t serial, com_io::completion_handler_t& handler) -> void
{
  auto slot = asio::get_associated_cancellation_slot(handler);
  if(!slot.is_connected())
  {
    return;
  }
  slot.assign(
    [weak = weak_from_this(), side, kind, serial](const asio::cancellation_type type) -> void
    {
      if(type == asio::cancellation_type::none)
      {
        return;
      }
      if(const auto link = weak.lock())
      {
        link->cancel_op(side, kind, serial);
      }
    });
}

///
///
auto memory_link::cancel_op(const std::size_t side, const op_kind kind, const std::uint64_t serial) -> void
{
  const auto lock = std::scoped_lock{mutex_};
  if(kind == op_kind::read)
  {
    auto& op = pipes_.at(side).reader;
    if(op && op->serial == serial)
    {
      finish(op, asio::error::operation_aborted, 0);
    }
  }
  else
  {
    auto& op = pipes_.at(1 - side).writer;
    if(op && op->serial == serial)
    {
      finish(op, asio::error::operation_aborted, 0);
    }
  }
}

///
///
auto memory_link::settle(pipe& p) -> void
{
  auto progressed = true;
  while(progressed)
  {
    progressed = false;
    if(p.reader)
    {
      if(p.ring.size() != 0)
      {
        const auto bytes = p.ring.pop(p.reader->buffers);
        finish(p.reader, {}, bytes);
        progressed = true;
      }
      else if(severed_)
      {
        finish(p.reader, asio::error::connection_reset, 0);
      }
      else if(p.writer_closed)
      {
        finish(p.reader, asio::error::eof, 0);
      }
    }
    if(p.writer)
    {
      if(severed_)
      {
        finish(p.writer, asio::error::connection_reset, 0);
      }
      else if(p.reader_closed)
      {
        finish(p.writer, asio::error::broken_pipe, 0);
      }
      else if(p.ring.space() != 0)
      {
        const auto bytes = p.ring.push(p.writer->buffers);
        finish(p.writer, {}, bytes);
        progressed = true;
      }
    }
  }
  changed_.notify_all();
}

///
///
memory_service::memory_service(asio::execution_context& context)
  : asio::execution_context::service{context}
{
}

///
///
auto memory_service::add(const std::weak_ptr<memory_link>& link) -> void
{
  const auto lock = std::scoped_lock{mutex_};
  std::erase_if(links_, [](const std::weak_ptr<memory_link>& known) -> bool { return known.expired(); });
  links_.push_back(link);
}

///
///
auto memory_service::shutdown() -> void
{
  auto links = std::vector<std::weak_ptr<memory_link>>{};
  {
    const auto lock = std::scoped_lock{mutex_};
    links.swap(links_);
  }
  for(const auto& weak : links)
  {
    if(const auto link = weak.lock())
    {
      link->abandon(context());
    }
  }
}

} // namespace arude::net::detail

namespace arude::net
{

///
///
memory_io::~memory_io() noexcept
{
  try
  {
    link_->close(side_);
  }
  catch(...) // NOLINT(bugprone-empty-catch): only a failing mutex can throw here, and a dtor has nowhere to report it.
  {
  }
}

///
///
auto memory_io::make_pair(
  const executor_type& first_executor, const executor_type& second_executor, const std::size_t capacity) -> pair_t
{
  auto link = std::make_shared<detail::memory_link>(std::max(capacity, std::size_t{1}));
  // Not make_unique: the ctor is private, and the factory is the only way in.
  return pair_t{
    std::unique_ptr<memory_io>{new memory_io{first_executor, link, 0}},
    std::unique_ptr<memory_io>{new memory_io{second_executor, link, 1}}};
}

///
///
auto memory_io::make_pair(const executor_type& executor, const std::size_t capacity) -> pair_t
{
  return make_pair(executor, executor, capacity);
}

///
///
auto memory_io::sever() -> void
{
  link_->sever();
}

///
///
memory_io::memory_io(executor_type executor, std::shared_ptr<detail::memory_link> link, const std::size_t side)
  : executor_{std::move(executor)}
  , link_{std::move(link)}
  , side_{side}
{
}

///
///
auto memory_io::do_get_executor() const -> executor_type
{
  return executor_;
}

///
///
auto memory_io::do_is_open() const -> bool
{
  return link_->is_open(side_);
}

///
///
auto memory_io::do_description() const -> std::string
{
  return std::format("memory {}/{}", link_->id(), side_ == 0 ? 'a' : 'b');
}

///
///
auto memory_io::do_read_some(const mutable_buffers_t& buffers, std::error_code& ec) -> std::size_t
{
  return link_->read_some(side_, buffers, ec);
}

///
///
auto memory_io::do_write_some(const const_buffers_t& buffers, std::error_code& ec) -> std::size_t
{
  return link_->write_some(side_, buffers, ec);
}

///
///
auto memory_io::do_async_read_some(const mutable_buffers_t& buffers, completion_handler_t handler) -> void
{
  link_->async_read_some(side_, buffers, std::move(handler), executor_);
}

///
///
auto memory_io::do_async_write_some(const const_buffers_t& buffers, completion_handler_t handler) -> void
{
  link_->async_write_some(side_, buffers, std::move(handler), executor_);
}

///
///
auto memory_io::do_cancel() -> void
{
  link_->cancel(side_);
}

///
///
auto memory_io::do_close() -> void
{
  link_->close(side_);
}

} // namespace arude::net
