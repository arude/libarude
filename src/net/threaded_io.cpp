///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::net::threaded_io, and the arude::net::detail::threaded_core its
/// worker threads share with it.
///

#include "arude/net/threaded_io.hpp"

#include "arude/exception.hpp"
#include "arude/exception_report.hpp"
#include "arude/log.hpp"
#include "arude/net/blocking_device.hpp"
#include "arude/net/com_io.hpp"
#include "arude/net/detail/shutdown_hooks.hpp"

#include <asio/append.hpp>
#include <asio/associated_cancellation_slot.hpp>
#include <asio/buffer.hpp>
#include <asio/cancellation_type.hpp>
#include <asio/error.hpp>
#include <asio/execution/outstanding_work.hpp>
#include <asio/execution_context.hpp>
#include <asio/post.hpp>
#include <asio/prefer.hpp>

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace arude::net::detail
{

namespace
{

///
/// Where an asynchronous operation's completion goes.
///
struct async_completion final
{
  com_io::completion_handler_t handler;
  // Tracks outstanding work, so the context keeps running while the
  // operation waits, as it would for a socket.
  com_io::executor_type executor;
  // The context the operation belongs to, so that its shutdown can drop it.
  asio::execution_context* context = nullptr;
};

///
/// Where a blocking caller waits for its operation's result.
///
struct sync_result final
{
  bool done = false;
  std::error_code ec;
  std::size_t bytes = 0;
};

///
/// An operation waiting for a worker: asynchronous, or a blocking caller's.
/// \tparam Buffers The operation's buffer list type.
///
template<typename Buffers>
struct job final
{
  Buffers buffers;
  std::optional<async_completion> async;
  sync_result* sync = nullptr;
  // Tells this operation apart from a later one, so that neither a late
  // cancellation nor a device call that outlived it reaches its successor.
  std::uint64_t serial = 0;
  // A cancellation came while the device was writing it, so it ends when the device returns.
  bool cancelled = false;
};

///
/// Which worker an operation waits for.
///
enum class direction : std::uint8_t
{
  read,
  write
};

///
/// Channel the transport logs to.
///
inline constexpr auto log_channel = std::string_view{"arude.net"};

///
/// Logs the exception being handled as an error. Must be called from a catch
/// block. Never throws, since its callers have nowhere to throw to.
/// \param description The device's description.
/// \param what What failed, as "reading".
///
auto log_device_failure(const std::string_view description, const std::string_view what) noexcept -> void
{
  try
  {
    ARUDE_LOGE(log_channel, "threaded_io: {} failed {}: {}", description, what, exception_report());
  }
  catch(...) // NOLINT(bugprone-empty-catch): logging itself failed, which leaves nothing to report it with.
  {
  }
}

///
/// Calls a device and turns an exception from it into an error, logged, since
/// a worker thread has nobody to throw to.
/// \param call The call, returning the bytes moved.
/// \param description The device's description, for the log.
/// \param what What the call does, as "reading", for the log.
/// \param ec Set to the error.
/// \return Bytes moved.
///
auto guarded_call(
  const auto& call, const std::string_view description, const std::string_view what, std::error_code& ec) -> std::size_t
{
  try
  {
    return call();
  }
  catch(...)
  {
    log_device_failure(description, what);
    ec = std::make_error_code(std::errc::io_error);
    return 0;
  }
}

} // namespace

///
/// The state a threaded_io's worker threads share with it.
///
/// One mutex guards everything but the device, which the workers call without
/// it. Completions are posted, never invoked here, so no handler runs under
/// the lock or on a worker thread.
///
class threaded_core final : public std::enable_shared_from_this<threaded_core>
{
public: // Structors
  ///
  /// Takes a device; no thread starts yet.
  /// \param executor Executor operations complete on by default.
  /// \param device The device.
  /// \param config How bytes are moved.
  ///
  threaded_core(
    com_io::executor_type executor, std::unique_ptr<blocking_device> device, const threaded_io_config& config);

public: // Methods
  ///
  /// \see com_io::is_open
  ///
  [[nodiscard]] auto is_open() -> bool;

  ///
  /// \see com_io::description
  ///
  [[nodiscard]] auto description() const -> const std::string&;

  ///
  /// \see com_io::read_some
  ///
  auto read_some(const com_io::mutable_buffers_t& buffers, std::error_code& ec) -> std::size_t;

  ///
  /// \see com_io::write_some
  ///
  auto write_some(const com_io::const_buffers_t& buffers, std::error_code& ec) -> std::size_t;

  ///
  /// \see com_io::async_read_some
  ///
  auto async_read_some(const com_io::mutable_buffers_t& buffers, com_io::completion_handler_t handler) -> void;

  ///
  /// \see com_io::async_write_some
  ///
  auto async_write_some(const com_io::const_buffers_t& buffers, com_io::completion_handler_t handler) -> void;

  ///
  /// \see com_io::cancel
  ///
  auto cancel() -> void;

  ///
  /// \see com_io::close
  ///
  auto close() -> void;

  ///
  /// Drops, without calling them, the waiting operations of one context.
  /// \param context The context shutting down.
  ///
  auto abandon(const asio::execution_context& context) -> void;

private: // Typedefs
  using read_job_t = job<com_io::mutable_buffers_t>;
  using write_job_t = job<com_io::const_buffers_t>;

private: // Methods
  ///
  /// Completes an operation and empties its slot; does nothing if it is empty.
  /// The lock must be held.
  ///
  template<typename Job>
  auto finish(std::optional<Job>& op, std::error_code ec, std::size_t bytes) -> void;

  ///
  /// Makes the job of an asynchronous operation, or completes it at once if
  /// there is nothing to wait for. The lock must be held.
  /// \return The job, or nothing if it was completed.
  ///
  template<typename Job>
  auto make_async_job(
    const std::optional<Job>& slot,
    const decltype(Job::buffers)& buffers,
    direction which,
    com_io::completion_handler_t& handler) -> std::optional<Job>;

  ///
  /// Runs a blocking caller's operation on its worker and waits for it.
  ///
  template<typename Job>
  auto
  run_blocking(std::optional<Job>& slot, const decltype(Job::buffers)& buffers, direction which, std::error_code& ec)
    -> std::size_t;

  ///
  /// Hooks an operation to its handler's cancellation slot, if it has one.
  ///
  auto hook_cancellation(direction which, std::uint64_t serial, com_io::completion_handler_t& handler) -> void;

  ///
  /// Ends one operation with operation_aborted, if it is still the one meant.
  ///
  auto cancel_op(direction which, std::uint64_t serial) -> void;

  ///
  /// Asks the device to end its calls in progress. An interrupt that fails
  /// only means they end with their poll interval, so it is not an error.
  ///
  auto interrupt_device() noexcept -> void;

  ///
  /// Starts a direction's worker if it has not started. The lock must be held.
  /// \throws std::system_error If the thread cannot start.
  ///
  auto start_worker(direction which) -> void;

  ///
  /// The read worker: reads from the device while a read waits.
  ///
  auto read_loop() -> void;

  ///
  /// The write worker: writes to the device while a write waits.
  ///
  auto write_loop() -> void;

private: // Variables
  com_io::executor_type executor_;
  std::unique_ptr<blocking_device> device_;
  std::string description_;
  std::mutex mutex_;
  // Wakes the workers.
  std::condition_variable work_;
  // Wakes blocking callers.
  std::condition_variable done_;
  bool closed_ = false;
  std::optional<read_job_t> reader_;
  std::optional<write_job_t> writer_;
  // What the device read and no read has taken yet: inbox_[inbox_begin_, inbox_end_).
  std::vector<std::byte> inbox_;
  std::size_t inbox_begin_ = 0;
  std::size_t inbox_end_ = 0;
  // An error the device reported with no read waiting, for the next read.
  std::error_code read_error_;
  std::vector<std::byte> outbox_;
  // The serial of the write the device is writing, 0 for none.
  std::uint64_t writing_ = 0;
  std::uint64_t next_serial_ = 0;
  std::thread read_thread_;
  std::thread write_thread_;
  shutdown_hooks hooks_;
};

///
///
threaded_core::threaded_core(
  com_io::executor_type executor, std::unique_ptr<blocking_device> device, const threaded_io_config& config)
  : executor_{std::move(executor)}
  , device_{std::move(device)}
  , description_{device_->description()}
  , outbox_(std::max(config.write_chunk, std::size_t{1}))
{
  const auto granularity = device_->read_granularity();
  const auto packets = std::max((config.read_chunk + granularity - 1) / granularity, std::size_t{1});
  inbox_.resize(packets * granularity);
}

///
///
auto threaded_core::is_open() -> bool
{
  const auto lock = std::scoped_lock{mutex_};
  return !closed_;
}

///
///
auto threaded_core::description() const -> const std::string&
{
  return description_;
}

///
///
auto threaded_core::read_some(const com_io::mutable_buffers_t& buffers, std::error_code& ec) -> std::size_t
{
  return run_blocking(reader_, buffers, direction::read, ec);
}

///
///
auto threaded_core::write_some(const com_io::const_buffers_t& buffers, std::error_code& ec) -> std::size_t
{
  return run_blocking(writer_, buffers, direction::write, ec);
}

///
///
auto threaded_core::async_read_some(const com_io::mutable_buffers_t& buffers, com_io::completion_handler_t handler)
  -> void
{
  const auto lock = std::scoped_lock{mutex_};
  if(auto op = make_async_job(reader_, buffers, direction::read, handler))
  {
    reader_ = std::move(op);
    work_.notify_all();
  }
}

///
///
auto threaded_core::async_write_some(const com_io::const_buffers_t& buffers, com_io::completion_handler_t handler)
  -> void
{
  const auto lock = std::scoped_lock{mutex_};
  if(auto op = make_async_job(writer_, buffers, direction::write, handler))
  {
    writer_ = std::move(op);
    work_.notify_all();
  }
}

///
///
auto threaded_core::cancel() -> void
{
  auto interrupt = false;
  {
    const auto lock = std::scoped_lock{mutex_};
    if(reader_ && reader_->async)
    {
      finish(reader_, asio::error::operation_aborted, 0);
    }
    if(writer_ && writer_->async)
    {
      if(writing_ == writer_->serial)
      {
        writer_->cancelled = true;
        interrupt = true;
      }
      else
      {
        finish(writer_, asio::error::operation_aborted, 0);
      }
    }
  }
  if(interrupt)
  {
    interrupt_device();
  }
}

///
///
auto threaded_core::close() -> void
{
  auto workers = std::array<std::thread, 2>{};
  {
    const auto lock = std::scoped_lock{mutex_};
    if(closed_)
    {
      return;
    }
    closed_ = true;
    // A read in progress is dropped with what it would have brought. A write
    // in progress cannot be taken back, so its worker reports it on the way out.
    finish(reader_, asio::error::operation_aborted, 0);
    if(writer_ && writing_ == writer_->serial)
    {
      writer_->cancelled = true;
    }
    else
    {
      finish(writer_, asio::error::operation_aborted, 0);
    }
    workers = {std::move(read_thread_), std::move(write_thread_)};
    work_.notify_all();
  }
  interrupt_device();
  for(auto& worker : workers)
  {
    if(!worker.joinable())
    {
      continue;
    }
    // Only a handler destroyed on a worker, which nothing here does on purpose,
    // could close from one; that worker is not in a device call, and leaves
    // as soon as this returns.
    if(worker.get_id() == std::this_thread::get_id())
    {
      worker.detach();
    }
    else
    {
      worker.join();
    }
  }
  device_->close();
}

///
///
auto threaded_core::abandon(const asio::execution_context& context) -> void
{
  // Moved out under the lock and destroyed after it: destroying a handler may
  // destroy the threaded_io that owns it, whose dtor takes the lock again.
  auto dropped = std::vector<com_io::completion_handler_t>{};
  {
    const auto lock = std::scoped_lock{mutex_};
    hooks_.forget(context);
    if(reader_ && reader_->async && reader_->async->context == &context)
    {
      dropped.push_back(std::move(reader_->async->handler));
      reader_.reset();
    }
    // Even while the device writes it: the serial keeps its worker from
    // reporting to whatever comes next.
    if(writer_ && writer_->async && writer_->async->context == &context)
    {
      dropped.push_back(std::move(writer_->async->handler));
      writer_.reset();
    }
  }
}

///
///
template<typename Job>
auto threaded_core::finish(std::optional<Job>& op, const std::error_code ec, const std::size_t bytes) -> void
{
  if(!op)
  {
    return;
  }
  auto taken = std::move(*op);
  op.reset();
  if(taken.async)
  {
    // The cancellation slot is left as it is, as Asio's own operations leave
    // it: its handler is a no-op once the serial has moved on, and clearing it
    // here, from a worker thread, would race with the slot's owner. Posted
    // through the handler itself, so that it runs on its associated executor.
    asio::post(taken.async->executor, asio::append(std::move(taken.async->handler), ec, bytes));
    return;
  }
  taken.sync->done = true;
  taken.sync->ec = ec;
  taken.sync->bytes = bytes;
  done_.notify_all();
}

///
///
template<typename Job>
auto threaded_core::make_async_job(
  const std::optional<Job>& slot,
  const decltype(Job::buffers)& buffers,
  const direction which,
  com_io::completion_handler_t& handler) -> std::optional<Job>
{
  const auto immediate = [this, &handler](const std::error_code ec) -> std::optional<Job>
  {
    asio::post(executor_, asio::append(std::move(handler), ec, std::size_t{0}));
    return std::nullopt;
  };
  if(closed_)
  {
    return immediate(asio::error::bad_descriptor);
  }
  if(buffers.empty())
  {
    return immediate({});
  }
  if(slot)
  {
    return immediate(asio::error::already_started);
  }
  start_worker(which);
  const auto serial = ++next_serial_;
  hook_cancellation(which, serial, handler);
  auto* const context = hooks_.enlist(executor_, shared_from_this());
  return Job{
    .buffers = buffers,
    .async =
      async_completion{
                       .handler = std::move(handler),
                       .executor = asio::prefer(executor_, asio::execution::outstanding_work_t::tracked),
                       .context = context},
    .serial = serial
  };
}

///
///
template<typename Job>
auto threaded_core::run_blocking(
  std::optional<Job>& slot, const decltype(Job::buffers)& buffers, const direction which, std::error_code& ec)
  -> std::size_t
{
  ec.clear();
  auto lock = std::unique_lock{mutex_};
  if(closed_)
  {
    ec = asio::error::bad_descriptor;
    return 0;
  }
  if(buffers.empty())
  {
    return 0;
  }
  if(slot)
  {
    ec = asio::error::already_started;
    return 0;
  }
  start_worker(which);
  auto result = sync_result{};
  slot.emplace(Job{.buffers = buffers, .sync = &result, .serial = ++next_serial_});
  work_.notify_all();
  done_.wait(lock, [&result] -> bool { return result.done; });
  ec = result.ec;
  return result.bytes;
}

///
///
auto threaded_core::hook_cancellation(
  const direction which, const std::uint64_t serial, com_io::completion_handler_t& handler) -> void
{
  auto slot = asio::get_associated_cancellation_slot(handler);
  if(!slot.is_connected())
  {
    return;
  }
  slot.assign(
    [weak = weak_from_this(), which, serial](const asio::cancellation_type type) -> void
    {
      if(type == asio::cancellation_type::none)
      {
        return;
      }
      if(const auto core = weak.lock())
      {
        core->cancel_op(which, serial);
      }
    });
}

///
///
auto threaded_core::cancel_op(const direction which, const std::uint64_t serial) -> void
{
  auto interrupt = false;
  {
    const auto lock = std::scoped_lock{mutex_};
    if(which == direction::read)
    {
      if(reader_ && reader_->serial == serial)
      {
        finish(reader_, asio::error::operation_aborted, 0);
      }
    }
    else if(writer_ && writer_->serial == serial)
    {
      if(writing_ == serial)
      {
        writer_->cancelled = true;
        interrupt = true;
      }
      else
      {
        finish(writer_, asio::error::operation_aborted, 0);
      }
    }
  }
  if(interrupt)
  {
    interrupt_device();
  }
}

///
///
auto threaded_core::interrupt_device() noexcept -> void
{
  try
  {
    device_->interrupt();
  }
  catch(...)
  {
    // Not fatal: the calls then end with their poll interval, as without an interrupt.
    log_device_failure(description_, "interrupting");
  }
}

///
///
auto threaded_core::start_worker(const direction which) -> void
{
  auto& worker = which == direction::read ? read_thread_ : write_thread_;
  if(worker.joinable())
  {
    return;
  }
  // The worker holds the core, so that it outlives a worker detached by close().
  if(which == direction::read)
  {
    worker = std::thread{[self = shared_from_this()] -> void { self->read_loop(); }};
  }
  else
  {
    worker = std::thread{[self = shared_from_this()] -> void { self->write_loop(); }};
  }
}

///
///
auto threaded_core::read_loop() -> void
{
  auto lock = std::unique_lock{mutex_};
  while(true)
  {
    // Closing ends any read, and none starts after it, so no read means none to come.
    while(!reader_)
    {
      if(closed_)
      {
        return;
      }
      work_.wait(lock);
    }
    if(inbox_begin_ != inbox_end_)
    {
      const auto bytes = asio::buffer_copy(
        reader_->buffers, asio::buffer(asio::buffer(inbox_) + inbox_begin_, inbox_end_ - inbox_begin_));
      inbox_begin_ += bytes;
      finish(reader_, {}, bytes);
      continue;
    }
    if(read_error_)
    {
      finish(reader_, std::exchange(read_error_, {}), 0);
      continue;
    }
    // The inbox is empty, so the device reads into all of it. A read cancelled
    // meanwhile leaves what arrives there for the next one.
    lock.unlock();
    auto ec = std::error_code{};
    const auto bytes = std::min(
      guarded_call([this, &ec] -> std::size_t { return device_->read_some(inbox_, ec); }, description_, "reading", ec),
      inbox_.size());
    lock.lock();
    inbox_begin_ = 0;
    inbox_end_ = bytes;
    read_error_ = ec;
  }
}

///
///
auto threaded_core::write_loop() -> void
{
  auto lock = std::unique_lock{mutex_};
  while(true)
  {
    // Closing ends any write not in the device, and the one in it below, and
    // none starts after it, so no write means none to come.
    while(!writer_)
    {
      if(closed_)
      {
        return;
      }
      work_.wait(lock);
    }
    // Gathered again on every attempt: only what the device takes counts, and
    // the caller writes the rest again from where it stopped.
    const auto size = asio::buffer_copy(asio::buffer(outbox_), writer_->buffers);
    const auto serial = writer_->serial;
    writing_ = serial;
    lock.unlock();
    auto ec = std::error_code{};
    const auto bytes = std::min(
      guarded_call(
        [this, &ec, size] -> std::size_t { return device_->write_some(std::span{outbox_}.first(size), ec); },
        description_,
        "writing",
        ec),
      size);
    lock.lock();
    writing_ = 0;
    if(!writer_ || writer_->serial != serial)
    {
      continue;
    }
    if(bytes != 0)
    {
      finish(writer_, {}, bytes);
    }
    else if(ec)
    {
      finish(writer_, ec, 0);
    }
    else if(writer_->cancelled)
    {
      finish(writer_, asio::error::operation_aborted, 0);
    }
  }
}

} // namespace arude::net::detail

namespace arude::net
{

///
///
threaded_io::threaded_io(
  executor_type executor,
  std::unique_ptr<blocking_device> device,
  const threaded_io_config& config,
  const std::source_location loc)
  : executor_{std::move(executor)}
{
  if(!device)
  {
    throw exception<>{"threaded_io: the device is null", loc};
  }
  core_ = std::make_shared<detail::threaded_core>(executor_, std::move(device), config);
}

///
///
threaded_io::~threaded_io() noexcept
{
  try
  {
    core_->close();
  }
  catch(...)
  {
    detail::log_device_failure(core_->description(), "closing");
  }
}

///
///
auto threaded_io::do_get_executor() const -> executor_type
{
  return executor_;
}

///
///
auto threaded_io::do_is_open() const -> bool
{
  return core_->is_open();
}

///
///
auto threaded_io::do_description() const -> std::string
{
  return core_->description();
}

///
///
auto threaded_io::do_read_some(const mutable_buffers_t& buffers, std::error_code& ec) -> std::size_t
{
  return core_->read_some(buffers, ec);
}

///
///
auto threaded_io::do_write_some(const const_buffers_t& buffers, std::error_code& ec) -> std::size_t
{
  return core_->write_some(buffers, ec);
}

///
///
auto threaded_io::do_async_read_some(const mutable_buffers_t& buffers, completion_handler_t handler) -> void
{
  core_->async_read_some(buffers, std::move(handler));
}

///
///
auto threaded_io::do_async_write_some(const const_buffers_t& buffers, completion_handler_t handler) -> void
{
  core_->async_write_some(buffers, std::move(handler));
}

///
///
auto threaded_io::do_cancel() -> void
{
  core_->cancel();
}

///
///
auto threaded_io::do_close() -> void
{
  core_->close();
}

} // namespace arude::net
