///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/exec/joining_scope.hpp"
#include "arude/exec/priority.hpp"
#include "arude/exec/scheduler_source.hpp"
#include "arude/type_name.hpp"

#include <stdexec/execution.hpp>

#include <atomic>
#include <concepts>
#include <exception>
#include <functional>
#include <source_location>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace arude::exec::detail
{

///
/// Whether something can be queued: a sender, or a callable taking nothing,
/// that can be copied or moved into the queued work as it is passed. A
/// move-only callable passed as an lvalue is refused here, rather than deep
/// inside the work it would have been captured by.
/// \tparam T The candidate, as forwarded: a reference for an lvalue.
///
template<typename T>
concept queueable_c = (stdexec::sender<std::remove_cvref_t<T>> || std::invocable<std::remove_cvref_t<T>&>) &&
                      std::constructible_from<std::remove_cvref_t<T>, T>;

///
/// Logs that queued work failed. What the error was is lost by then; the
/// work had nobody to report to but the log.
/// \param owner The class that queued the work.
/// \param error The exception the work ended with.
///
auto report_queued_error(std::string_view owner, const std::exception_ptr& error) noexcept -> void;

///
/// \see report_queued_error(), for an error that is not an exception.
/// \param owner The class that queued the work.
///
auto report_queued_error(std::string_view owner) noexcept -> void;

///
/// Reports a scope_owner destroyed without join_queued_work() having run, and
/// ends the process: the work it queued may already be using members that
/// are gone.
/// \param owner The class that forgot.
///
[[noreturn]] auto unjoined_scope_owner(std::string_view owner) noexcept -> void;

///
/// Turns what was queued into a sender that runs on a scheduler, discards
/// its values, and reports its errors rather than passing them on, which is
/// what stdexec::spawn requires.
/// \tparam TOwner The class queueing, named in a report.
/// \param scheduler Where the work runs.
/// \param work A sender, which starts on the scheduler, or a callable taking
///        nothing, which is called there.
/// \return The sender.
///
template<typename TOwner>
auto make_queued(stdexec::scheduler auto scheduler, queueable_c auto&& work);

} // namespace arude::exec::detail

// NOLINTNEXTLINE(readability-identifier-naming): the suffix is what keeps the name out of a client's ADL set.
namespace arude::exec::scope_owner_ // Protection from unintended ADL.
{

///
/// A base that keeps a scope for a class's asynchronous work, and queues work
/// into it.
///
/// The deriving class queues work with queue(), which runs it on a scheduler
/// from its source, at a priority of its choosing, within the scope this base
/// keeps — or within a joining_scope of its own, for finer control over what
/// is stopped and when.
///
/// Work in the scope may use the deriving class's members, which is the point
/// of it, so it has to be stopped and joined before any of them goes. A base
/// cannot do that by itself: C++ destroys a class's members before any of its
/// bases. So the deriving class's dtor calls join_queued_work() before it does
/// anything else, and this base's dtor checks that it did. If it did not, the
/// process ends there and then, naming the class, rather than going on to use
/// what has been freed:
///
/// \code{.cpp}
/// class widget final : private arude::exec::scope_owner<widget>
/// {
/// public:
///   ~widget() { join_queued_work(); } // First, before any member goes.
///
///   auto refresh() -> void
///   {
///     queue([this] { cache_ = load(); }, arude::exec::priority::low);
///   }
///
/// private:
///   std::string cache_;
/// };
/// \endcode
///
/// It combines with arude::pimpl_owner in either order. The join happens in
/// the deriving dtor, before either base is destroyed, so work touching
/// impl() is done by the time the implementation goes.
///
/// \tparam TSelf The deriving class, named when its dtor forgets the join.
/// \tparam TSource Where schedulers come from: the process-wide context by
///         default, a source_ref to a context or pool the class is given, or
///         a strand_source, to limit how much of the work runs at once.
///
/// \note A class further down that queues work using members of its own has
/// to call join_queued_work() first in its own dtor too. A second call is
/// harmless, but this base cannot tell whether a derived class's members are
/// still there.
///
/// \note Errors do not escape queued work: one the work ends with is logged
/// on the "arude.exec" channel and goes no further.
///
template<typename TSelf, scheduler_source_c TSource = global_source>
class scope_owner
{
  // The structors are private with the deriving class as a friend, so that
  // only the class named as TSelf can derive from this: TSelf is what a
  // forgotten join is reported against.
  friend TSelf;

public: // Structors
  ///
  /// Queued work holds on to the owner, so it is not copied.
  ///
  scope_owner(const scope_owner&) = delete;

  ///
  /// \see scope_owner(const scope_owner&)
  ///
  scope_owner(scope_owner&&) = delete;

public: // Operators
  ///
  /// \see scope_owner(const scope_owner&)
  ///
  auto operator=(const scope_owner&) -> scope_owner& = delete;

  ///
  /// \see scope_owner(const scope_owner&)
  ///
  auto operator=(scope_owner&&) -> scope_owner& = delete;

protected: // Methods
  ///
  /// Queues work into this base's scope.
  ///
  /// Once join_queued_work() has begun, the work is dropped without running.
  ///
  /// \param work A sender, which starts on the scheduler, or a callable
  ///        taking nothing, which is called there. Its result is discarded.
  /// \param prio The priority to run it at.
  /// \param location The call site a failure reports. Left to its default.
  /// \throws What the source throws when asked for a scheduler: for
  ///         global_source, arude::exception if the process-wide context is
  ///         not running.
  ///
  auto queue(
    detail::queueable_c auto&& work,
    priority prio = priority::normal,
    std::source_location location = std::source_location::current()) -> void;

  ///
  /// Queues work into a scope of the caller's.
  ///
  /// The scope's stop and join are the caller's to arrange; this base's
  /// join_queued_work() does not touch it.
  ///
  /// \param scope The scope the work joins.
  /// \param work A sender or a callable, as for the overload above.
  /// \param prio The priority to run it at.
  /// \param location The call site a failure reports. Left to its default.
  /// \throws What the source throws, as for the overload above.
  ///
  auto queue(
    joining_scope& scope,
    detail::queueable_c auto&& work,
    priority prio = priority::normal,
    std::source_location location = std::source_location::current()) -> void;

  ///
  /// Stops the work in this base's scope that has not run, and waits for
  /// what has. The deriving class's dtor calls this first.
  ///
  /// Calling it again does nothing. Must not be called from a thread the
  /// work needs to finish, such as the only worker of its pool.
  ///
  auto join_queued_work() noexcept -> void;

  ///
  /// This base's scope, for its token or to request its stop.
  /// \return The scope.
  ///
  [[nodiscard]] auto scope() -> joining_scope&;

  ///
  /// Where schedulers come from.
  /// \return The source.
  ///
  [[nodiscard]] auto source() -> TSource&;

private: // Structors
  ///
  /// Ctor with a default-constructed source, which for global_source means
  /// the process-wide context.
  ///
  scope_owner()
    requires std::default_initializable<TSource>
  = default;

  ///
  /// Ctor with a given source.
  /// \param source Where schedulers come from.
  ///
  explicit scope_owner(TSource source) noexcept(std::is_nothrow_move_constructible_v<TSource>);

  ///
  /// Ctor that builds the source in place, for one that cannot be moved, such
  /// as a strand_source.
  /// \param tag Selects this ctor.
  /// \param args What the source's ctor takes.
  /// \throws What the source's ctor throws.
  ///
  explicit scope_owner(std::in_place_t tag, auto&&... args)
    requires std::constructible_from<TSource, decltype(args)...>;

  ///
  /// Dtor, which ends the process unless the scope was joined first.
  /// The one exception is a deriving class whose ctor throws before it has
  /// queued anything: its dtor never runs, and there is no work to join.
  /// \see the class description.
  ///
  ~scope_owner() noexcept;

private: // Variables
  // A stateless source, as global_source is, takes no room.
  [[no_unique_address]] TSource source_;
  joining_scope scope_;

  // Whether the scope may hold work: set once anything is queued into it or
  // it is handed out. Until then there is nothing a forgotten join could
  // leave running.
  std::atomic<bool> used_ = false;

  // Exceptions in flight when this was built. More at destruction means it is
  // being unwound, which is how a deriving class's throwing ctor destroys it:
  // without running the deriving dtor, and so without the join.
  int uncaught_at_construction_ = std::uncaught_exceptions();
};

} // namespace arude::exec::scope_owner_

namespace arude::exec::detail
{

///
///
template<typename TOwner>
auto make_queued(stdexec::scheduler auto scheduler, queueable_c auto&& work)
{
  using work_t = std::remove_cvref_t<decltype(work)>;

  auto started = [&]() -> auto
  {
    if constexpr(stdexec::sender<work_t>)
    {
      return stdexec::starts_on(std::move(scheduler), std::forward<decltype(work)>(work));
    }
    else
    {
      return stdexec::schedule(std::move(scheduler)) | stdexec::then(
                                                         [call = std::forward<decltype(work)>(work)]() mutable -> void
                                                         {
                                                           if constexpr(std::is_void_v<std::invoke_result_t<work_t&>>)
                                                           {
                                                             std::invoke(call);
                                                           }
                                                           else
                                                           {
                                                             std::ignore = std::invoke(call);
                                                           }
                                                         });
    }
  }();

  return std::move(started) |
         stdexec::then([]([[maybe_unused]] auto&&... values) noexcept -> void {}) |
         stdexec::upon_error(
           []<typename TError>([[maybe_unused]] TError&& error) noexcept -> void
           {
             if constexpr(std::same_as<std::remove_cvref_t<TError>, std::exception_ptr>)
             {
               report_queued_error(type_name<TOwner>(), error);
             }
             else
             {
               report_queued_error(type_name<TOwner>());
             }
           });
}

} // namespace arude::exec::detail

// NOLINTNEXTLINE(readability-identifier-naming): the suffix is what keeps the name out of a client's ADL set.
namespace arude::exec::scope_owner_ // Protection from unintended ADL.
{

///
///
template<typename TSelf, scheduler_source_c TSource>
auto scope_owner<TSelf, TSource>::queue(
  detail::queueable_c auto&& work, const priority prio, const std::source_location location) -> void
{
  used_.store(true, std::memory_order_relaxed);
  queue(scope_, std::forward<decltype(work)>(work), prio, location);
}

///
///
template<typename TSelf, scheduler_source_c TSource>
auto scope_owner<TSelf, TSource>::queue(
  joining_scope& scope, detail::queueable_c auto&& work, const priority prio, const std::source_location location)
  -> void
{
  stdexec::spawn(
    detail::make_queued<TSelf>(detail::scheduler_from(source_, prio, location), std::forward<decltype(work)>(work)),
    scope.token());
}

///
///
template<typename TSelf, scheduler_source_c TSource>
auto scope_owner<TSelf, TSource>::join_queued_work() noexcept -> void
{
  scope_.request_stop();
  scope_.join();
}

///
///
template<typename TSelf, scheduler_source_c TSource>
auto scope_owner<TSelf, TSource>::scope() -> joining_scope&
{
  used_.store(true, std::memory_order_relaxed);
  return scope_;
}

///
///
template<typename TSelf, scheduler_source_c TSource>
auto scope_owner<TSelf, TSource>::source() -> TSource&
{
  return source_;
}

///
///
template<typename TSelf, scheduler_source_c TSource>
scope_owner<TSelf, TSource>::scope_owner(TSource source) noexcept(std::is_nothrow_move_constructible_v<TSource>)
  : source_{std::move(source)}
{
}

///
///
template<typename TSelf, scheduler_source_c TSource>
scope_owner<TSelf, TSource>::scope_owner([[maybe_unused]] const std::in_place_t tag, auto&&... args)
  requires std::constructible_from<TSource, decltype(args)...>
  : source_(std::forward<decltype(args)>(args)...)
{
}

///
///
template<typename TSelf, scheduler_source_c TSource>
scope_owner<TSelf, TSource>::~scope_owner() noexcept
{
  // Unwound before anything was queued, as when the deriving class's ctor
  // throws early, there is no work to outlive anything, and the scope's own
  // dtor joins it empty. Every other unjoined end is the mistake this checks.
  const auto unwound_unused =
    std::uncaught_exceptions() > uncaught_at_construction_ && !used_.load(std::memory_order_relaxed);
  if(!scope_.is_joined() && !unwound_unused)
  {
    detail::unjoined_scope_owner(type_name<TSelf>());
  }
}

} // namespace arude::exec::scope_owner_

namespace arude::exec
{

///
/// The name to inherit from: arude::exec::scope_owner.
/// The class itself is declared one namespace deeper so that deriving from it
/// does not pull arude::exec, and its free functions such as start() and
/// shutdown(), into the deriving class's ADL set; the same arrangement as
/// arude::pimpl_owner.
///
/// \tparam TSelf The deriving class.
/// \tparam TSource Where schedulers come from.
/// \see arude::exec::scope_owner_::scope_owner
///
template<typename TSelf, scheduler_source_c TSource = global_source>
// NOLINTNEXTLINE(readability-identifier-naming): a _t suffix would rename the type consumers inherit from.
using scope_owner = scope_owner_::scope_owner<TSelf, TSource>;

} // namespace arude::exec
