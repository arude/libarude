///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::exec::strand, which limits how much of the work scheduled through it
/// runs at once, with arude::exec::strand_scheduler, the scheduler it hands
/// out over another one, arude::exec::strand_sender and arude::exec::strand_env,
/// what that scheduler's schedule() returns, and the operation state behind it.
///
#pragma once

#include <stdexec/execution.hpp>

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <source_location>
#include <type_traits>
#include <utility>

namespace arude::exec
{

// Only held by pointer and passed by reference until it is defined below.
class strand;

// Returned by strand::scheduler() before they are defined, since each holds
// the one before it by value and so needs the complete type.
template<stdexec::scheduler TScheduler>
class strand_scheduler;

template<stdexec::scheduler TScheduler>
class strand_sender;

} // namespace arude::exec

namespace arude::exec::detail
{

///
/// How an operation's schedule on the scheduler underneath ended.
///
enum class strand_completion : std::uint8_t
{
  value,    ///< It ran; the operation completes with set_value, unless its stop was requested.
  stopped,  ///< It was stopped; the operation completes with set_stopped.
  completed ///< It failed, and the operation has already passed the error on.
};

///
/// The intrusive node every operation queued on a strand starts with.
///
/// The strand knows nothing of the receiver or the scheduler behind a task,
/// only how to start it on its scheduler and how to complete it, so queueing
/// allocates nothing.
///
struct strand_task
{
  ///
  /// Starts the task's schedule on the scheduler underneath the strand.
  /// \param task The task, which the callee casts back to its own type.
  ///
  using start_fn_t = auto(strand_task& task) noexcept -> void;

  ///
  /// Completes the task's receiver.
  /// \param task The task, which the callee casts back to its own type.
  /// \param stopped True to complete with set_stopped regardless of the stop
  ///        token, false to complete with set_value unless a stop was
  ///        requested.
  ///
  using complete_fn_t = auto(strand_task& task, bool stopped) noexcept -> void;

  start_fn_t* launch = nullptr;    ///< Never null once queued.
  complete_fn_t* finish = nullptr; ///< Never null once queued.
  strand_task* next = nullptr;     ///< The next task in the strand's queue.
};

///
/// The one way into a strand, kept apart from its public interface so that
/// only an operation state and its receiver can reach it.
///
struct strand_access final
{
  ///
  /// Starts a task on the strand: at once if it has a free slot, otherwise
  /// once it reaches the front of the queue.
  /// \param owner The strand.
  /// \param task The task, which must stay where it is until it has completed.
  ///
  static auto enqueue(strand& owner, strand_task& task) noexcept -> void;

  ///
  /// Reports that a task's schedule on the scheduler underneath has ended,
  /// which completes the task and goes on with the next one in its slot.
  /// \param owner The strand.
  /// \param task The task. Not touched where how is completed, since the
  ///        task may be gone by then.
  /// \param how How the schedule ended.
  ///
  static auto arrived(strand& owner, strand_task& task, strand_completion how) noexcept -> void;
};

///
/// A strand sender's completion signatures: those of a plain schedule, plus
/// every error the scheduler underneath can send.
/// \tparam TErrors The errors of the scheduler underneath.
///
template<typename... TErrors>
using strand_signatures_t =
  stdexec::completion_signatures<stdexec::set_value_t(), stdexec::set_stopped_t(), stdexec::set_error_t(TErrors)...>;

// Pointed at by the receiver before it is defined.
template<typename TScheduler, typename TReceiver>
class strand_operation;

///
/// The receiver connected to the scheduler underneath a strand, which tells
/// the strand when its operation's turn on that scheduler has come.
///
/// \tparam TScheduler The scheduler underneath.
/// \tparam TReceiver The receiver of the strand's operation.
///
template<typename TScheduler, typename TReceiver>
class strand_receiver final
{
public: // Typedefs
  /// Marks this as a receiver to stdexec.
  // NOLINTNEXTLINE(readability-identifier-naming): stdexec's spelling.
  using receiver_concept = stdexec::receiver_tag;

public: // Structors
  ///
  /// Ctor.
  /// \param operation The strand's operation this reports for.
  ///
  explicit strand_receiver(strand_operation<TScheduler, TReceiver>& operation) noexcept;

public: // Methods
  ///
  /// The operation's turn has come: it runs.
  ///
  auto set_value() noexcept -> void;

  ///
  /// The scheduler underneath was stopped: the operation completes stopped.
  ///
  auto set_stopped() noexcept -> void;

  ///
  /// The scheduler underneath failed: the operation passes the error on.
  /// \param error The error.
  ///
  auto set_error(auto&& error) noexcept -> void;

  ///
  /// The environment of the operation's own receiver, so that the scheduler
  /// underneath sees its stop token.
  /// \return That environment.
  ///
  [[nodiscard]] auto get_env() const noexcept -> stdexec::env_of_t<TReceiver>;

private: // Variables
  strand_operation<TScheduler, TReceiver>* operation_;
};

///
/// The operation state of the sender a strand_scheduler hands out.
///
/// Starting it queues it on the strand. Once it has a slot, it is scheduled on
/// the scheduler underneath, and completed there with set_value, or with
/// set_stopped where a stop was requested in the meantime or the scheduler
/// underneath stopped it. An operation that follows another in the same slot
/// may instead run straight after it, on the same thread.
///
/// \tparam TScheduler The scheduler underneath.
/// \tparam TReceiver The receiver to complete.
///
template<typename TScheduler, typename TReceiver>
class strand_operation final : private strand_task
{
  friend class strand_receiver<TScheduler, TReceiver>;

public: // Typedefs
  /// Marks this as an operation state to stdexec.
  // NOLINTNEXTLINE(readability-identifier-naming): stdexec's spelling.
  using operation_state_concept = stdexec::operation_state_tag;

public: // Structors
  ///
  /// Ctor, which queues nothing yet.
  /// \param owner The strand to queue on.
  /// \param scheduler The scheduler to run on once the strand allows it.
  /// \param receiver The receiver to complete.
  ///
  strand_operation(strand& owner, TScheduler scheduler, TReceiver receiver);

  ///
  /// The strand holds a pointer to this, so it stays where it was built.
  ///
  strand_operation(const strand_operation&) = delete;

  ///
  /// \see strand_operation(const strand_operation&)
  ///
  strand_operation(strand_operation&&) = delete;

  ///
  /// Default dtor.
  ///
  ~strand_operation() noexcept = default;

public: // Operators
  ///
  /// \see strand_operation(const strand_operation&)
  ///
  auto operator=(const strand_operation&) -> strand_operation& = delete;

  ///
  /// \see strand_operation(const strand_operation&)
  ///
  auto operator=(strand_operation&&) -> strand_operation& = delete;

public: // Methods
  ///
  /// Queues the operation on the strand.
  ///
  auto start() noexcept -> void;

private: // Typedefs
  using underlying_t =
    stdexec::connect_result_t<stdexec::schedule_result_t<TScheduler&>, strand_receiver<TScheduler, TReceiver>>;

  ///
  /// Converts to the operation's state on the scheduler underneath, so that
  /// std::optional::emplace() builds that state in place: it can be neither
  /// copied nor moved.
  ///
  struct connector final
  {
    strand_operation* operation; ///< The operation to connect.

    ///
    /// Connects the operation to the scheduler underneath.
    /// \return The state, built where the conversion is used.
    ///
    // Defined here rather than after the class: MSVC cannot parse an
    // out-of-line conversion to a member alias of the enclosing template.
    // NOLINTNEXTLINE(google-explicit-constructor): implicit, so that emplace() can use it.
    operator underlying_t() const noexcept
    {
      return stdexec::connect(
        stdexec::schedule(operation->scheduler_), strand_receiver<TScheduler, TReceiver>{*operation});
    }
  };

  // Connecting happens when the operation's turn comes, inside start(), which
  // cannot report a failure.
  static_assert(
    noexcept(stdexec::connect(
      stdexec::schedule(std::declval<TScheduler&>()), std::declval<strand_receiver<TScheduler, TReceiver>>())),
    "A strand needs a scheduler whose schedule() and connect() do not throw.");

private: // Methods
  ///
  /// Schedules the operation on the scheduler underneath; what the strand
  /// calls through strand_task::launch.
  /// \param task This operation, as the strand saw it.
  ///
  static auto start_underlying(strand_task& task) noexcept -> void;

  ///
  /// Completes the receiver; what the strand calls through
  /// strand_task::finish.
  /// \param task This operation, as the strand saw it.
  /// \param stopped Whether to complete stopped regardless of the stop token.
  ///
  static auto complete(strand_task& task, bool stopped) noexcept -> void;

private: // Variables
  strand* strand_;
  TScheduler scheduler_;
  TReceiver receiver_;

  // Connected only when the operation's turn comes, not in the ctor: the
  // connection holds a pointer to this, and an operation state still being
  // returned from connect() that points into itself is taken by the static
  // analyser for the address of a temporary escaping. After the scheduler it
  // is scheduled on, which it may refer to.
  std::optional<underlying_t> underlying_;
};

} // namespace arude::exec::detail

namespace arude::exec
{

///
/// Limits how many of the operations scheduled through it run at once.
///
/// A strand adapts other schedulers: strand::scheduler() wraps one, and what
/// is scheduled through the result runs on the scheduler wrapped, but never
/// more than limit() of it at a time, counted across every scheduler the
/// strand has wrapped. With the default limit of 1 it serialises the work, as
/// a classic strand does, so that work touching the same state needs no lock
/// of its own:
///
/// \code{.cpp}
/// auto pool = arude::exec::thread_pool{4};
/// auto serial = arude::exec::strand{};
/// auto scheduler = serial.scheduler(pool.scheduler(arude::exec::priority::low));
/// stdexec::spawn(stdexec::schedule(scheduler) | stdexec::then([&]() noexcept { ++counter; }),
///                scope.get_token());
/// \endcode
///
/// Operations start in the order they were started on the strand; with a
/// limit above 1 they may finish in any order. An operation holds its slot
/// until its completion returns, so work attached to it that runs inline, such
/// as stdexec::then, counts as part of it, while work moved elsewhere, as with
/// stdexec::continues_on, does not.
///
/// A slot that frees up goes straight on with the next operation waiting, on
/// the same thread, for up to max_batch operations in a row. After that it
/// schedules the next one on its own scheduler again, so that a busy strand
/// does not keep a thread of a shared pool to itself.
///
/// \note A stop requested for an operation still waiting its turn takes
/// effect when the turn comes: it then completes with set_stopped without
/// running, and the slot goes on with the next.
///
/// \note The strand can be neither copied nor moved: every scheduler it
/// handed out points at it. It has to outlive every operation scheduled
/// through it; see the dtor.
///
class strand final
{
  friend struct detail::strand_access;

public: // Constants
  ///
  /// How many operations a slot runs in a row, on the thread it is on, before
  /// it schedules the next on its scheduler again.
  ///
  static constexpr auto max_batch = std::size_t{16};

public: // Structors
  ///
  /// Ctor.
  /// \param limit How many operations may run at once, at least 1.
  /// \param location The call site a failure reports. Left to its default.
  /// \throws arude::exception If limit is 0.
  ///
  explicit strand(std::size_t limit = 1, std::source_location location = std::source_location::current());

  ///
  /// Dtor, which waits for every slot to let go of the strand.
  ///
  /// Even after the last operation has completed, its slot still has to look
  /// at the queue to find it empty, and that is what this waits for; an
  /// operation still running is waited for in the same way. An operation
  /// still waiting in the queue would be left behind, so the process ends
  /// instead, as it does when the strand is destroyed from work running on
  /// it, which could never be waited for.
  ///
  ~strand() noexcept;

  ///
  /// Schedulers point at the strand, so it is not copied.
  ///
  strand(const strand&) = delete;

  ///
  /// Schedulers point at the strand, so it is not moved either.
  ///
  strand(strand&&) = delete;

public: // Operators
  ///
  /// \see strand(const strand&)
  ///
  auto operator=(const strand&) -> strand& = delete;

  ///
  /// \see strand(strand&&)
  ///
  auto operator=(strand&&) -> strand& = delete;

public: // Methods
  ///
  /// A scheduler that runs on another, within this strand's limit.
  ///
  /// The scheduler wrapped may be any stdexec scheduler. Wrapping two of a
  /// pool's priorities with the same strand puts all of their work under the
  /// one limit; which priority the next operation in a slot was scheduled at
  /// only matters when the slot schedules it anew.
  ///
  /// The scheduler's schedule(), and connecting what it returns, must not
  /// throw: an operation does both when its turn comes, from start(), which
  /// cannot report a failure. Connecting a sender of the result fails to
  /// compile where they may.
  ///
  /// \tparam TScheduler The scheduler's type.
  /// \param underlying The scheduler to run on.
  /// \return The scheduler, valid as long as this strand is.
  ///
  template<stdexec::scheduler TScheduler>
  [[nodiscard]] auto scheduler(TScheduler underlying) -> strand_scheduler<TScheduler>;

  ///
  /// How many operations may run at once.
  /// \return The limit, as given to the ctor.
  ///
  [[nodiscard]] auto limit() const -> std::size_t;

private: // Methods
  ///
  /// \see detail::strand_access::enqueue()
  ///
  auto enqueue(detail::strand_task& task) noexcept -> void;

  ///
  /// \see detail::strand_access::arrived()
  ///
  auto arrived(detail::strand_task& task, detail::strand_completion how) noexcept -> void;

  ///
  /// What a slot does: completes a task, then goes on with the next until the
  /// queue is empty or it hands the next to its scheduler.
  /// \param task The first task.
  /// \param how How its schedule ended.
  ///
  auto run(detail::strand_task& task, detail::strand_completion how) noexcept -> void;

  ///
  /// Takes the task at the front of the queue, or gives up the caller's slot
  /// where there is none.
  /// \return The task, or nullptr once the slot has been given up.
  ///
  [[nodiscard]] auto take_next() noexcept -> detail::strand_task*;

private: // Variables
  std::mutex mutex_;
  std::condition_variable idle_;
  detail::strand_task* head_ = nullptr;
  detail::strand_task* tail_ = nullptr;
  std::size_t running_ = 0;
  std::size_t limit_;
  bool destroying_ = false;
};

///
/// A scheduler that runs on another one, within the limit of a strand.
///
/// A cheap value type: a pointer to the strand and a copy of the scheduler
/// underneath. Two compare equal where both are the same. Get one from
/// arude::exec::strand::scheduler().
///
/// What it schedules completes with set_value() on a thread of the scheduler
/// underneath, or with set_stopped() where a stop was requested before it ran
/// or the scheduler underneath stopped it. It completes with an error only
/// where the scheduler underneath does, so over an arude::exec::pool_scheduler
/// it can be handed to stdexec::spawn directly.
///
/// \tparam TScheduler The scheduler underneath.
///
template<stdexec::scheduler TScheduler>
class strand_scheduler final
{
  friend class strand;
  friend class strand_sender<TScheduler>;

public: // Typedefs
  /// Marks this as a scheduler to stdexec.
  // NOLINTNEXTLINE(readability-identifier-naming): stdexec's spelling.
  using scheduler_concept = stdexec::scheduler_tag;

public: // Methods
  ///
  /// A sender that completes within the strand's limit, on the scheduler
  /// underneath.
  /// \return The sender.
  ///
  [[nodiscard]] auto schedule() const noexcept(std::is_nothrow_copy_constructible_v<TScheduler>)
    -> strand_sender<TScheduler>;

  ///
  /// The scheduler underneath.
  /// \return The scheduler.
  ///
  [[nodiscard]] auto underlying() const -> const TScheduler&;

  ///
  /// Whether two schedulers use the same strand over the same scheduler.
  /// \param lhs One scheduler.
  /// \param rhs The other.
  /// \return True where they do.
  ///
  [[nodiscard]] friend auto operator==(const strand_scheduler& lhs, const strand_scheduler& rhs) -> bool = default;

private: // Structors
  ///
  /// Ctor, which only the strand calls.
  /// \param owner The strand.
  /// \param underlying The scheduler to run on.
  ///
  strand_scheduler(strand& owner, TScheduler underlying) noexcept(std::is_nothrow_move_constructible_v<TScheduler>);

private: // Variables
  strand* strand_;
  TScheduler underlying_;
};

///
/// The environment of a strand_sender: it completes on its scheduler, unless
/// it fails.
///
/// \tparam TScheduler The scheduler underneath.
///
template<stdexec::scheduler TScheduler>
class strand_env final
{
public: // Structors
  ///
  /// Ctor.
  /// \param scheduler The scheduler the sender completes on.
  ///
  explicit strand_env(const strand_scheduler<TScheduler>& scheduler) noexcept(
    std::is_nothrow_copy_constructible_v<TScheduler>);

public: // Methods
  ///
  /// The scheduler a successful completion happens on.
  /// \param tag The query asked, which selects this overload.
  /// \return The scheduler.
  ///
  [[nodiscard]] auto
  query([[maybe_unused]] stdexec::get_completion_scheduler_t<stdexec::set_value_t> tag) const noexcept
    -> strand_scheduler<TScheduler>;

  ///
  /// The scheduler a stopped completion happens on.
  /// \param tag The query asked, which selects this overload.
  /// \return The scheduler.
  ///
  [[nodiscard]] auto
  query([[maybe_unused]] stdexec::get_completion_scheduler_t<stdexec::set_stopped_t> tag) const noexcept
    -> strand_scheduler<TScheduler>;

private: // Variables
  strand_scheduler<TScheduler> scheduler_;
};

///
/// The sender strand_scheduler::schedule() returns.
///
/// \tparam TScheduler The scheduler underneath.
///
template<stdexec::scheduler TScheduler>
class strand_sender final
{
  friend class strand_scheduler<TScheduler>;

public: // Typedefs
  /// Marks this as a sender to stdexec.
  // NOLINTNEXTLINE(readability-identifier-naming): stdexec's spelling.
  using sender_concept = stdexec::sender_tag;

  /// How it completes: with no value, or stopped, or with an error the
  /// scheduler underneath sends.
  // NOLINTNEXTLINE(readability-identifier-naming): stdexec's spelling.
  using completion_signatures =
    stdexec::error_types_of_t<stdexec::schedule_result_t<TScheduler&>, stdexec::env<>, detail::strand_signatures_t>;

public: // Methods
  ///
  /// Connects the sender to a receiver.
  /// \tparam TReceiver The receiver's type.
  /// \param receiver The receiver to complete.
  /// \return The operation state, which queues on the strand on start().
  /// \throws What connecting to the scheduler underneath throws.
  ///
  template<stdexec::receiver TReceiver>
  [[nodiscard]] auto connect(TReceiver receiver) const -> detail::strand_operation<TScheduler, TReceiver>;

  ///
  /// The sender's attributes.
  /// \return Its environment, naming the scheduler it completes on.
  ///
  [[nodiscard]] auto get_env() const noexcept -> strand_env<TScheduler>;

private: // Structors
  ///
  /// Ctor, which only the scheduler calls.
  /// \param scheduler The scheduler the sender runs on.
  ///
  explicit strand_sender(const strand_scheduler<TScheduler>& scheduler) noexcept(
    std::is_nothrow_copy_constructible_v<TScheduler>);

private: // Variables
  strand_scheduler<TScheduler> scheduler_;
};

} // namespace arude::exec

namespace arude::exec::detail
{

///
///
template<typename TScheduler, typename TReceiver>
strand_receiver<TScheduler, TReceiver>::strand_receiver(strand_operation<TScheduler, TReceiver>& operation) noexcept
  : operation_{&operation}
{
}

///
///
template<typename TScheduler, typename TReceiver>
auto strand_receiver<TScheduler, TReceiver>::set_value() noexcept -> void
{
  strand_access::arrived(*operation_->strand_, *operation_, strand_completion::value);
}

///
///
template<typename TScheduler, typename TReceiver>
auto strand_receiver<TScheduler, TReceiver>::set_stopped() noexcept -> void
{
  strand_access::arrived(*operation_->strand_, *operation_, strand_completion::stopped);
}

///
///
template<typename TScheduler, typename TReceiver>
auto strand_receiver<TScheduler, TReceiver>::set_error(auto&& error) noexcept -> void
{
  // Completing the receiver may end the operation, so what the strand needs
  // afterwards is taken first.
  auto& owner = *operation_->strand_;
  auto& task = static_cast<strand_task&>(*operation_);
  stdexec::set_error(std::move(operation_->receiver_), std::forward<decltype(error)>(error));
  strand_access::arrived(owner, task, strand_completion::completed);
}

///
///
template<typename TScheduler, typename TReceiver>
auto strand_receiver<TScheduler, TReceiver>::get_env() const noexcept -> stdexec::env_of_t<TReceiver>
{
  return stdexec::get_env(operation_->receiver_);
}

///
///
template<typename TScheduler, typename TReceiver>
strand_operation<TScheduler, TReceiver>::strand_operation(strand& owner, TScheduler scheduler, TReceiver receiver)
  : strand_task{.launch = &start_underlying, .finish = &complete}
  , strand_{&owner}
  , scheduler_{std::move(scheduler)}
  , receiver_{std::move(receiver)}
{
}

///
///
template<typename TScheduler, typename TReceiver>
auto strand_operation<TScheduler, TReceiver>::start() noexcept -> void
{
  strand_access::enqueue(*strand_, *this);
}

///
///
template<typename TScheduler, typename TReceiver>
auto strand_operation<TScheduler, TReceiver>::start_underlying(strand_task& task) noexcept -> void
{
  auto& self = static_cast<strand_operation&>(task);
  stdexec::start(self.underlying_.emplace(connector{.operation = &self}));
}

///
///
template<typename TScheduler, typename TReceiver>
auto strand_operation<TScheduler, TReceiver>::complete(strand_task& task, const bool stopped) noexcept -> void
{
  auto& self = static_cast<strand_operation&>(task);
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
template<stdexec::scheduler TScheduler>
auto strand::scheduler(TScheduler underlying) -> strand_scheduler<TScheduler>
{
  return strand_scheduler<TScheduler>{*this, std::move(underlying)};
}

///
///
template<stdexec::scheduler TScheduler>
auto strand_scheduler<TScheduler>::schedule() const noexcept(std::is_nothrow_copy_constructible_v<TScheduler>)
  -> strand_sender<TScheduler>
{
  return strand_sender<TScheduler>{*this};
}

///
///
template<stdexec::scheduler TScheduler>
auto strand_scheduler<TScheduler>::underlying() const -> const TScheduler&
{
  return underlying_;
}

///
///
template<stdexec::scheduler TScheduler>
strand_scheduler<TScheduler>::strand_scheduler(strand& owner, TScheduler underlying) noexcept(
  std::is_nothrow_move_constructible_v<TScheduler>)
  : strand_{&owner}
  , underlying_{std::move(underlying)}
{
}

///
///
template<stdexec::scheduler TScheduler>
strand_env<TScheduler>::strand_env(const strand_scheduler<TScheduler>& scheduler) noexcept(
  std::is_nothrow_copy_constructible_v<TScheduler>)
  : scheduler_{scheduler}
{
}

///
///
template<stdexec::scheduler TScheduler>
auto strand_env<TScheduler>::query(
  [[maybe_unused]] const stdexec::get_completion_scheduler_t<stdexec::set_value_t> tag) const noexcept
  -> strand_scheduler<TScheduler>
{
  return scheduler_;
}

///
///
template<stdexec::scheduler TScheduler>
auto strand_env<TScheduler>::query(
  [[maybe_unused]] const stdexec::get_completion_scheduler_t<stdexec::set_stopped_t> tag) const noexcept
  -> strand_scheduler<TScheduler>
{
  return scheduler_;
}

///
///
template<stdexec::scheduler TScheduler>
template<stdexec::receiver TReceiver>
auto strand_sender<TScheduler>::connect(TReceiver receiver) const -> detail::strand_operation<TScheduler, TReceiver>
{
  return detail::strand_operation<TScheduler, TReceiver>{
    *scheduler_.strand_, scheduler_.underlying_, std::move(receiver)};
}

///
///
template<stdexec::scheduler TScheduler>
auto strand_sender<TScheduler>::get_env() const noexcept -> strand_env<TScheduler>
{
  return strand_env<TScheduler>{scheduler_};
}

///
///
template<stdexec::scheduler TScheduler>
strand_sender<TScheduler>::strand_sender(const strand_scheduler<TScheduler>& scheduler) noexcept(
  std::is_nothrow_copy_constructible_v<TScheduler>)
  : scheduler_{scheduler}
{
}

} // namespace arude::exec
