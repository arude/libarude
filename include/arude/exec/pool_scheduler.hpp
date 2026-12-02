///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::exec::pool_scheduler, the scheduler of an arude::exec::thread_pool,
/// with arude::exec::pool_sender, the sender its schedule() returns,
/// arude::exec::pool_env, that sender's environment, and the operation state
/// behind it.
///
#pragma once

#include "arude/exec/priority.hpp"

#include <stdexec/execution.hpp>

#include <type_traits>
#include <utility>

namespace arude::exec
{

// Only held by pointer and passed by reference here; the full type is in
// arude/exec/thread_pool.hpp, which includes this header.
class thread_pool;

} // namespace arude::exec

namespace arude::exec::detail
{

///
/// The intrusive node every operation queued on a thread pool starts with.
///
/// The pool knows nothing of the receiver behind a task, only how to run it,
/// so queueing allocates nothing: the node lives in the operation state, which
/// stays put from start() until it completes.
///
struct pool_task
{
  ///
  /// What running a task calls.
  /// \param task The task, which the callee casts back to its own type.
  /// \param stopped True where the pool is being destroyed and the task is
  ///        completed without running, false where it runs normally.
  ///
  using execute_fn_t = auto(pool_task& task, bool stopped) noexcept -> void;

  execute_fn_t* execute = nullptr; ///< Runs the task; never null once queued.
  pool_task* next = nullptr;       ///< The next task in whichever queue holds this one.
};

///
/// The one way into a thread pool's queues, kept apart from the pool's public
/// interface so that only an operation state can reach it.
///
struct pool_access final
{
  ///
  /// Queues a task on a pool.
  /// \param pool The pool to run the task on.
  /// \param task The task, which must stay where it is until it has run.
  /// \param prio The queue it goes on.
  ///
  static auto enqueue(thread_pool& pool, pool_task& task, priority prio) noexcept -> void;
};

///
/// The operation state of the sender a pool_scheduler hands out.
///
/// Starting it queues it on the pool; the worker that takes it off the queue
/// completes the receiver with set_value, or with set_stopped where a stop was
/// requested in the meantime or the pool is going away.
///
/// \tparam TReceiver The receiver to complete.
///
template<typename TReceiver>
class pool_operation final : private pool_task
{
public: // Typedefs
  /// Marks this as an operation state to stdexec.
  // NOLINTNEXTLINE(readability-identifier-naming): stdexec's spelling.
  using operation_state_concept = stdexec::operation_state_tag;

public: // Structors
  ///
  /// Ctor, which queues nothing yet.
  /// \param pool The pool to run on.
  /// \param prio The queue to run from.
  /// \param receiver The receiver to complete.
  ///
  pool_operation(thread_pool& pool, priority prio, TReceiver receiver) noexcept(
    std::is_nothrow_move_constructible_v<TReceiver>);

  ///
  /// The pool holds a pointer to this, so it stays where it was built.
  ///
  pool_operation(const pool_operation&) = delete;

  ///
  /// \see pool_operation(const pool_operation&)
  ///
  pool_operation(pool_operation&&) = delete;

  ///
  /// Default dtor.
  ///
  ~pool_operation() noexcept = default;

public: // Operators
  ///
  /// \see pool_operation(const pool_operation&)
  ///
  auto operator=(const pool_operation&) -> pool_operation& = delete;

  ///
  /// \see pool_operation(const pool_operation&)
  ///
  auto operator=(pool_operation&&) -> pool_operation& = delete;

public: // Methods
  ///
  /// Queues the operation on the pool.
  ///
  auto start() noexcept -> void;

private: // Methods
  ///
  /// Completes the receiver; what the pool calls through pool_task::execute.
  /// \param task This operation, as the pool saw it.
  /// \param stopped Whether the pool is completing it without running it.
  ///
  static auto run(pool_task& task, bool stopped) noexcept -> void;

private: // Variables
  thread_pool* pool_;
  priority priority_;
  TReceiver receiver_;
};

} // namespace arude::exec::detail

namespace arude::exec
{

// Returned by pool_scheduler::schedule() before it is defined, since it holds
// a scheduler by value and so needs the complete type.
class pool_sender;

///
/// The scheduler of an arude::exec::thread_pool at one priority.
///
/// A cheap value type: a pointer to the pool and the priority, copied freely.
/// Two schedulers compare equal where both are the same. Get one from
/// arude::exec::thread_pool::scheduler(); the pool must outlive every sender
/// scheduled through it.
///
/// What it schedules completes with set_value() on one of the pool's threads,
/// or with set_stopped() where a stop was requested before it ran, or where the
/// pool was destroyed first. It never completes with an error, so it can be
/// handed to stdexec::spawn directly.
///
class pool_scheduler final
{
  friend class thread_pool;
  friend class pool_sender;

public: // Typedefs
  /// Marks this as a scheduler to stdexec.
  // NOLINTNEXTLINE(readability-identifier-naming): stdexec's spelling.
  using scheduler_concept = stdexec::scheduler_tag;

public: // Methods
  ///
  /// A sender that completes on one of the pool's threads.
  /// \return The sender.
  ///
  [[nodiscard]] auto schedule() const noexcept -> pool_sender;

  ///
  /// The priority this scheduler queues at.
  /// \return The priority.
  ///
  [[nodiscard]] auto priority() const -> exec::priority;

  ///
  /// What a pool's threads guarantee each other: they run in parallel.
  /// \param tag The query asked, which selects this overload.
  /// \return stdexec::forward_progress_guarantee::parallel.
  ///
  [[nodiscard]] static constexpr auto query([[maybe_unused]] stdexec::get_forward_progress_guarantee_t tag) noexcept
    -> stdexec::forward_progress_guarantee;

  ///
  /// Whether two schedulers queue on the same pool at the same priority.
  /// \param lhs One scheduler.
  /// \param rhs The other.
  /// \return True where they do.
  ///
  [[nodiscard]] friend auto operator==(const pool_scheduler& lhs, const pool_scheduler& rhs) noexcept -> bool = default;

private: // Structors
  ///
  /// Ctor, which only the pool calls.
  /// \param pool The pool to queue on.
  /// \param prio The priority to queue at.
  ///
  pool_scheduler(thread_pool& pool, exec::priority prio) noexcept;

private: // Variables
  thread_pool* pool_;
  exec::priority priority_;
};

///
/// The environment of a pool_sender: it completes on its scheduler, however it
/// completes.
///
class pool_env final
{
public: // Structors
  ///
  /// Ctor.
  /// \param scheduler The scheduler the sender completes on.
  ///
  explicit pool_env(const pool_scheduler& scheduler) noexcept;

public: // Methods
  ///
  /// The scheduler a successful completion happens on.
  /// \param tag The query asked, which selects this overload.
  /// \return The scheduler.
  ///
  [[nodiscard]] auto query(
    [[maybe_unused]] stdexec::get_completion_scheduler_t<stdexec::set_value_t> tag) const noexcept -> pool_scheduler;

  ///
  /// The scheduler a stopped completion happens on.
  /// \param tag The query asked, which selects this overload.
  /// \return The scheduler.
  ///
  [[nodiscard]] auto query(
    [[maybe_unused]] stdexec::get_completion_scheduler_t<stdexec::set_stopped_t> tag) const noexcept -> pool_scheduler;

private: // Variables
  pool_scheduler scheduler_;
};

///
/// The sender pool_scheduler::schedule() returns.
///
class pool_sender final
{
  friend class pool_scheduler;

public: // Typedefs
  /// Marks this as a sender to stdexec.
  // NOLINTNEXTLINE(readability-identifier-naming): stdexec's spelling.
  using sender_concept = stdexec::sender_tag;

  /// How it completes: with no value, or stopped; never with an error.
  // NOLINTNEXTLINE(readability-identifier-naming): stdexec's spelling.
  using completion_signatures = stdexec::completion_signatures<stdexec::set_value_t(), stdexec::set_stopped_t()>;

public: // Methods
  ///
  /// Connects the sender to a receiver.
  /// \tparam TReceiver The receiver's type.
  /// \param receiver The receiver to complete.
  /// \return The operation state, which queues on start().
  ///
  template<stdexec::receiver TReceiver>
  [[nodiscard]] auto connect(TReceiver receiver) const noexcept(std::is_nothrow_move_constructible_v<TReceiver>)
    -> detail::pool_operation<TReceiver>;

  ///
  /// The sender's attributes.
  /// \return Its environment, naming the scheduler it completes on.
  ///
  [[nodiscard]] auto get_env() const noexcept -> pool_env;

private: // Structors
  ///
  /// Ctor, which only the scheduler calls.
  /// \param scheduler The scheduler the sender runs on.
  ///
  explicit pool_sender(const pool_scheduler& scheduler) noexcept;

private: // Variables
  pool_scheduler scheduler_;
};

} // namespace arude::exec

namespace arude::exec::detail
{

///
///
template<typename TReceiver>
pool_operation<TReceiver>::pool_operation(thread_pool& pool, const priority prio, TReceiver receiver) noexcept(
  std::is_nothrow_move_constructible_v<TReceiver>)
  : pool_task{.execute = &run}
  , pool_{&pool}
  , priority_{prio}
  , receiver_{std::move(receiver)}
{
}

///
///
template<typename TReceiver>
auto pool_operation<TReceiver>::start() noexcept -> void
{
  pool_access::enqueue(*pool_, *this, priority_);
}

///
///
template<typename TReceiver>
auto pool_operation<TReceiver>::run(pool_task& task, const bool stopped) noexcept -> void
{
  auto& self = static_cast<pool_operation&>(task);
  if(stopped || stdexec::get_stop_token(stdexec::get_env(self.receiver_)).stop_requested())
  {
    stdexec::set_stopped(std::move(self.receiver_));
  }
  else
  {
    stdexec::set_value(std::move(self.receiver_));
  }
}

} // namespace arude::exec::detail

namespace arude::exec
{

///
///
inline auto pool_scheduler::schedule() const noexcept -> pool_sender
{
  return pool_sender{*this};
}

///
///
inline auto pool_scheduler::priority() const -> exec::priority
{
  return priority_;
}

///
///
constexpr auto pool_scheduler::query([[maybe_unused]] const stdexec::get_forward_progress_guarantee_t tag) noexcept
  -> stdexec::forward_progress_guarantee
{
  return stdexec::forward_progress_guarantee::parallel;
}

///
///
inline pool_scheduler::pool_scheduler(thread_pool& pool, const exec::priority prio) noexcept
  : pool_{&pool}
  , priority_{prio}
{
}

///
///
inline pool_env::pool_env(const pool_scheduler& scheduler) noexcept
  : scheduler_{scheduler}
{
}

///
///
inline auto pool_env::query(
  [[maybe_unused]] const stdexec::get_completion_scheduler_t<stdexec::set_value_t> tag) const noexcept -> pool_scheduler
{
  return scheduler_;
}

///
///
inline auto
pool_env::query([[maybe_unused]] const stdexec::get_completion_scheduler_t<stdexec::set_stopped_t> tag) const noexcept
  -> pool_scheduler
{
  return scheduler_;
}

///
///
template<stdexec::receiver TReceiver>
auto pool_sender::connect(TReceiver receiver) const noexcept(std::is_nothrow_move_constructible_v<TReceiver>)
  -> detail::pool_operation<TReceiver>
{
  return detail::pool_operation<TReceiver>{*scheduler_.pool_, scheduler_.priority_, std::move(receiver)};
}

///
///
inline auto pool_sender::get_env() const noexcept -> pool_env
{
  return pool_env{scheduler_};
}

///
///
inline pool_sender::pool_sender(const pool_scheduler& scheduler) noexcept
  : scheduler_{scheduler}
{
}

} // namespace arude::exec
