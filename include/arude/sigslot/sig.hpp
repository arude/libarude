///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/sigslot/collector.hpp"
#include "arude/sigslot/connection.hpp"
#include "arude/sigslot/detail/connect_options.hpp"
#include "arude/sigslot/detail/connection_node.hpp"
#include "arude/sigslot/detail/node_ptr.hpp"
#include "arude/sigslot/detail/result_range.hpp"
#include "arude/sigslot/detail/slot_list.hpp"
#include "arude/sigslot/detail/slot_node.hpp"
#include "arude/sigslot/group.hpp"
#include "arude/sigslot/thread_policy.hpp"

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <functional>
#include <iterator>
#include <mutex>
#include <optional>
#include <ranges>
#include <type_traits>
#include <utility>
#include <vector>

namespace arude::sigslot
{

namespace detail
{

///
/// Whether sig accepts a signature, a collector and a thread policy together:
/// a void or movable object return type other than void_result, which stands
/// for void, and other than the two tags std::optional cannot hold; no rvalue
/// reference parameter; and a collector for the results
/// that returns a value rather than a reference, since the results it would
/// refer into are gone once the emission returns.
///
/// \tparam Collector The collector.
/// \tparam ThreadPolicy The thread policy.
/// \tparam R The return type.
/// \tparam Args The parameter types.
///
template<typename Collector, typename ThreadPolicy, typename R, typename... Args>
concept sig_parameters_c =
  thread_policy_c<ThreadPolicy> &&
  (std::is_void_v<R> || (std::is_object_v<R> && std::move_constructible<R>)) &&
  !std::same_as<std::remove_cv_t<R>, void_result> &&
  !std::same_as<std::remove_cv_t<R>, std::nullopt_t> &&
  !std::same_as<std::remove_cv_t<R>, std::in_place_t> &&
  (!std::is_rvalue_reference_v<Args> && ...) &&
  collector_c<Collector, result_range<ThreadPolicy, R(Args...)>> &&
  !std::is_reference_v<std::invoke_result_t<Collector&, result_range<ThreadPolicy, R(Args...)>&>>;

} // namespace detail

///
/// A signal: a list of slots, called in order whenever it is emitted.
///
/// Declared for the specialisation on a function type, which is the only
/// definition; anything else for Signature fails to compile.
///
/// \tparam Signature The signal's signature, R(Args...).
/// \tparam Collector What an emission does with the slots' results.
/// \tparam ThreadPolicy single_thread or multi_thread, or a policy of one's own.
///
template<
  typename Signature,
  typename Collector = default_collector_policy_t,
  thread_policy_c ThreadPolicy = default_thread_policy_t>
class sig;

///
/// A signal: a list of slots, called in order whenever it is emitted.
///
/// \code{.cpp}
/// arude::sigslot::sig<void(int)> changed;
///
/// const auto connection = changed.connect([](int value) -> void { std::println("{}", value); });
/// changed(42);              // Prints 42.
/// connection.disconnect();
/// \endcode
///
/// **Who may do what.** connect() is const and emitting is not, so a class can
/// hand out its signals as const references: whoever holds one can connect,
/// but only the class can emit. A signal is movable, which leaves the source
/// empty but usable, and not copyable.
///
/// **Emission.** Emitting takes a snapshot of the slot list and calls the slots
/// in order, without holding any lock. A slot may connect, disconnect, block,
/// emit this signal again, or destroy it: the emission walks its snapshot,
/// which nothing changes. Slots connected during an emission are not called by
/// it. Slots disconnected or blocked during it are skipped, if their turn has
/// not come yet.
///
/// **Disconnecting.** Disconnecting a slot destroys its callable at once, or
/// when its last running call returns. What is left of the slot, its
/// bookkeeping, stays in the list until the next connect(), disconnect_all(),
/// or emission that starts while no other is under way, and size() and
/// emission skip it until then.
///
/// **Arguments.** Each slot receives the emission's arguments as lvalues, so a
/// slot taking a parameter by value gets its own copy and every slot sees the
/// same values. That also means a slot taking a non-const reference to a
/// by-value parameter can change what later slots see. A parameter that is an
/// rvalue reference is refused, since no slot could take it after the first.
///
/// **Results.** The Collector decides what emitting returns. The default
/// returns nothing for a void signal and a std::vector of every slot's result
/// otherwise; arude/sigslot/collector.hpp has the others. A reference return
/// type is refused, since the results are kept between the call and the
/// collector, and so is a collector that returns a reference. void_result is
/// refused as a return type, since it is what a void signal yields.
///
/// **Exceptions.** A slot that throws ends the emission: the exception
/// propagates from the emission, and the remaining slots are not called. The
/// signal and its slots are left as they were.
///
/// **Threads.** With multi_thread, every member may be called from any thread
/// at once, except that the signal must not be moved or destroyed while
/// another thread uses it. Two threads emitting at once may call the same slot
/// at once. A disconnect() that has returned stops every call that has not yet
/// passed its check, in every emission; a call that already has still runs.
/// With single_thread, a signal and its connections belong to one thread.
///
/// \tparam R The return type, which must be void or a movable object type.
/// \tparam Args The parameter types, none of them an rvalue reference.
/// \tparam Collector What an emission does with the slots' results.
/// \tparam ThreadPolicy single_thread or multi_thread, or a policy of one's own.
///
template<typename R, typename... Args, typename Collector, thread_policy_c ThreadPolicy>
  requires detail::sig_parameters_c<Collector, ThreadPolicy, R, Args...>
class sig<R(Args...), Collector, ThreadPolicy> final
{
public: // Typedefs
  ///
  /// What emitting returns.
  ///
  using result_t = std::invoke_result_t<Collector&, detail::result_range<ThreadPolicy, R(Args...)>&>;

public: // Structors
  ///
  /// Default ctor, with no slots. Allocates nothing until the first connect().
  ///
  sig() = default;

  ///
  /// Not copyable: a copy could share no connection with the original, so it
  /// could only ever be an empty signal under a misleading name.
  ///
  sig(const sig&) = delete;

  ///
  /// Move ctor, taking over the slots and leaving other empty and usable.
  /// Connections stay valid, and refer to the slots where they now are.
  ///
  /// \param other The signal to move from, which no other thread may be using.
  ///
  sig(sig&& other) noexcept;

  ///
  /// Dtor, disconnecting every slot, including any a callable's destructor
  /// connects while that happens. An emission still running in a slot of this
  /// signal finishes on its snapshot, and skips every slot not yet called.
  ///
  ~sig();

public: // Operators
  ///
  /// Not copyable.
  ///
  auto operator=(const sig&) -> sig& = delete;

  ///
  /// Move operator, disconnecting this signal's slots and taking over other's.
  /// Safe against self-assignment.
  ///
  /// \param other The signal to move from, left empty and usable. No other
  ///        thread may be using it.
  /// \return This signal.
  ///
  auto operator=(sig&& other) noexcept -> sig&;

  ///
  /// Emits the signal.
  /// \param args The arguments, passed to every slot as lvalues.
  /// \return Whatever the collector returns.
  /// \throws Whatever a slot or the collector throws, and std::system_error
  ///         if multi_thread's mutex cannot be locked.
  ///
  auto operator()(Args... args) -> result_t;

public: // Methods
  ///
  /// Connects a callable as a slot.
  ///
  /// \code{.cpp}
  /// std::ignore = changed.connect(log_change);
  /// const auto connection = changed.connect(validate, arude::sigslot::group{-1}, arude::sigslot::at_front);
  /// std::ignore = changed.connect(&view::redraw, view_ptr); // Called on *view_ptr while it lives.
  /// \endcode
  ///
  /// \tparam F The callable's type.
  /// \tparam Options The options' types.
  /// \param callable The callable, decayed and stored in the slot. It is called
  ///        with Args&... and must return something convertible to R, or
  ///        anything for a void signal. It may be move-only. A member function
  ///        pointer is called on the first tracked object.
  /// \param options In any order: at most one group, by default group zero,
  ///        and at most one placement, by default at_back, which say where the
  ///        slot goes (\see arude/sigslot/group.hpp); and any number of objects
  ///        to track, each a std::weak_ptr or a std::shared_ptr. Every call
  ///        locks the tracked objects and holds them until it returns, so none
  ///        can be destroyed while the slot runs. Once any has expired, the
  ///        slot is disconnected instead of called. A std::shared_ptr is only
  ///        observed, never kept alive.
  /// \return The connection to the new slot. Discarding it is allowed, but has
  ///         to be explicit: std::ignore = sig.connect(...).
  /// \throws std::bad_alloc, and whatever constructing the callable throws.
  ///         The signal is unchanged if anything throws.
  ///
  template<typename F, typename... Options>
    requires detail::connect_options_c<Options...> &&
             detail::slot_callable_c<F, detail::slot_kind::plain, detail::first_tracked_t<Options...>, R, Args...>
  [[nodiscard]] auto connect(F&& callable, const Options&... options) const -> connection;

  ///
  /// Connects a callable as a slot that is handed its own connection, for a
  /// slot that may want to disconnect or block itself.
  ///
  /// \code{.cpp}
  /// std::ignore = changed.connect_extended([](arude::sigslot::connection& self, int value) -> void {
  ///   if(value == 0)
  ///   {
  ///     self.disconnect(); // Only ever reacts to the first zero.
  ///   }
  /// });
  /// \endcode
  ///
  /// The connection is made for each call, so an extended slot costs a
  /// reference count per call that a plain one does not.
  ///
  /// \tparam F The callable's type.
  /// \tparam Options The options' types.
  /// \param callable The callable, as for connect(), but called with a
  ///        connection& to its own slot ahead of Args&... .
  /// \param options As for connect().
  /// \return The connection to the new slot, equal to the one the slot is
  ///         handed. Discarding it has to be explicit, as for connect().
  /// \throws As for connect().
  ///
  template<typename F, typename... Options>
    requires detail::connect_options_c<Options...> &&
             detail::slot_callable_c<F, detail::slot_kind::extended, detail::first_tracked_t<Options...>, R, Args...>
  [[nodiscard]] auto connect_extended(F&& callable, const Options&... options) const -> connection;

  ///
  /// Disconnects every slot. Every slot is closed before any callable is
  /// destroyed, so an emission in progress skips every slot it has not called
  /// yet, even while those destructors run. A slot connected after this begins
  /// is a new connection and stays connected.
  ///
  auto disconnect_all() noexcept -> void;

  ///
  /// \return How many slots are connected, blocked ones included.
  ///
  [[nodiscard]] auto size() const -> std::size_t;

  ///
  /// \return Whether no slot is connected.
  ///
  [[nodiscard]] auto empty() const -> bool;

private: // Typedefs
  using list_t = detail::slot_list<ThreadPolicy, R(Args...)>;
  using list_sptr_t = detail::node_ptr<list_t>;
  using node_t = detail::slot_node_base<ThreadPolicy, R(Args...)>;
  using node_sptr_t = detail::node_ptr<node_t>;

private: // Methods
  ///
  /// Adds a newly made slot to the list under the lock.
  ///
  /// \param node The slot, which this disconnects if adding it fails, since
  ///        nothing else ever would.
  /// \param position Where it goes.
  /// \return The connection to it.
  /// \throws std::bad_alloc, leaving the signal unchanged.
  ///
  auto attach(node_sptr_t node, detail::slot_position position) const -> connection;

  ///
  /// Adds a slot to the list, copying the list if anyone besides this signal
  /// refers to it, and dropping disconnected slots on the way.
  ///
  /// \param node The slot to add.
  /// \param position Where it goes.
  /// \return The list replaced, if it was, so that the caller can release it
  ///         after unlocking.
  /// \throws std::bad_alloc, leaving the list unchanged.
  ///
  auto insert(node_sptr_t node, detail::slot_position position) const -> list_sptr_t;

  ///
  /// \param entry An entry of the slot list.
  /// \return Whether its slot is disconnected, and so may be dropped from the
  ///         list.
  ///
  static auto disconnected(const list_t::entry& entry) -> bool;

  ///
  /// Takes the slot list out of this signal, under its lock.
  /// \return The list, or null if there was none.
  ///
  auto take() noexcept -> list_sptr_t;

  ///
  /// Disconnects every slot in a list taken out of a signal. Called without the
  /// lock, since destroying a callable runs code of the user's.
  ///
  /// \param list The list, or null.
  ///
  static auto disconnect_each(const list_sptr_t& list) noexcept -> void;

  ///
  /// \return A reference to the current slot list, taken under the lock.
  ///
  auto snapshot() const -> list_sptr_t;

  ///
  /// Like snapshot(), but first drops disconnected slots from the list if
  /// nobody besides this signal refers to it. Emitting calls this because it
  /// is the last point at which the emission knows this signal still exists.
  ///
  /// \return A reference to the current slot list, taken under the lock.
  ///
  auto pruned_snapshot() -> list_sptr_t;

private: // Variables
  // Mutable, because connect() is const: connecting changes which slots the
  // signal calls, which is what a const signal is meant to allow.
  mutable ThreadPolicy::mutex_t mutex_;
  mutable list_sptr_t slots_;
};

///
///
template<typename R, typename... Args, typename Collector, thread_policy_c ThreadPolicy>
  requires detail::sig_parameters_c<Collector, ThreadPolicy, R, Args...>
sig<R(Args...), Collector, ThreadPolicy>::sig(sig&& other) noexcept
  : slots_{std::exchange(other.slots_, {})} // No lock: nothing else may be using other.
{
}

///
///
template<typename R, typename... Args, typename Collector, thread_policy_c ThreadPolicy>
  requires detail::sig_parameters_c<Collector, ThreadPolicy, R, Args...>
sig<R(Args...), Collector, ThreadPolicy>::~sig()
{
  // No lock: nothing else may be using a signal being destroyed. Again until
  // nothing is left, because a callable's destructor may connect a new slot to
  // this very signal, which would otherwise outlive it connected and keep its
  // captures for good.
  while(const auto list = std::exchange(slots_, {}))
  {
    disconnect_each(list);
  }
}

///
///
template<typename R, typename... Args, typename Collector, thread_policy_c ThreadPolicy>
  requires detail::sig_parameters_c<Collector, ThreadPolicy, R, Args...>
auto sig<R(Args...), Collector, ThreadPolicy>::operator=(sig&& other) noexcept -> sig&
{
  if(this != &other)
  {
    // One lock at a time, so two signals moved into each other from two
    // threads cannot deadlock.
    auto incoming = other.take();
    auto outgoing = list_sptr_t{};
    {
      const auto lock = std::scoped_lock{mutex_};
      outgoing = std::exchange(slots_, std::move(incoming));
    }
    disconnect_each(outgoing);
  }
  return *this;
}

///
///
template<typename R, typename... Args, typename Collector, thread_policy_c ThreadPolicy>
  requires detail::sig_parameters_c<Collector, ThreadPolicy, R, Args...>
auto sig<R(Args...), Collector, ThreadPolicy>::operator()(Args... args) -> result_t
{
  // Nothing after taking the snapshot touches this signal again, so a slot may
  // destroy it: the range owns its snapshot and the collector is a local.
  auto results = detail::result_range<ThreadPolicy, R(Args...)>{pruned_snapshot(), args...};
  // NOLINTNEXTLINE(misc-const-correctness): a collector's call operator may be non-const and keep state.
  auto collector = Collector{};
  return std::invoke(collector, results);
}

///
///
template<typename R, typename... Args, typename Collector, thread_policy_c ThreadPolicy>
  requires detail::sig_parameters_c<Collector, ThreadPolicy, R, Args...>
template<typename F, typename... Options>
  requires detail::connect_options_c<Options...> &&
           detail::slot_callable_c<F, detail::slot_kind::plain, detail::first_tracked_t<Options...>, R, Args...>
auto sig<R(Args...), Collector, ThreadPolicy>::connect(F&& callable, const Options&... options) const -> connection
{
  return attach(
    detail::make_slot_node_from_options<ThreadPolicy, R(Args...), detail::slot_kind::plain>(
      std::forward<F>(callable), options...),
    detail::position_of(options...));
}

///
///
template<typename R, typename... Args, typename Collector, thread_policy_c ThreadPolicy>
  requires detail::sig_parameters_c<Collector, ThreadPolicy, R, Args...>
template<typename F, typename... Options>
  requires detail::connect_options_c<Options...> &&
           detail::slot_callable_c<F, detail::slot_kind::extended, detail::first_tracked_t<Options...>, R, Args...>
auto sig<R(Args...), Collector, ThreadPolicy>::connect_extended(F&& callable, const Options&... options) const
  -> connection
{
  return attach(
    detail::make_slot_node_from_options<ThreadPolicy, R(Args...), detail::slot_kind::extended>(
      std::forward<F>(callable), options...),
    detail::position_of(options...));
}

///
///
template<typename R, typename... Args, typename Collector, thread_policy_c ThreadPolicy>
  requires detail::sig_parameters_c<Collector, ThreadPolicy, R, Args...>
auto sig<R(Args...), Collector, ThreadPolicy>::disconnect_all() noexcept -> void
{
  disconnect_each(take());
}

///
///
template<typename R, typename... Args, typename Collector, thread_policy_c ThreadPolicy>
  requires detail::sig_parameters_c<Collector, ThreadPolicy, R, Args...>
auto sig<R(Args...), Collector, ThreadPolicy>::size() const -> std::size_t
{
  const auto list = snapshot();
  if(!list)
  {
    return 0;
  }
  return static_cast<std::size_t>(
    std::ranges::count_if(list->entries(), [](const auto& entry) -> bool { return entry.node->connected(); }));
}

///
///
template<typename R, typename... Args, typename Collector, thread_policy_c ThreadPolicy>
  requires detail::sig_parameters_c<Collector, ThreadPolicy, R, Args...>
auto sig<R(Args...), Collector, ThreadPolicy>::empty() const -> bool
{
  const auto list = snapshot();
  return !list ||
         std::ranges::none_of(list->entries(), [](const auto& entry) -> bool { return entry.node->connected(); });
}

///
///
template<typename R, typename... Args, typename Collector, thread_policy_c ThreadPolicy>
  requires detail::sig_parameters_c<Collector, ThreadPolicy, R, Args...>
auto sig<R(Args...), Collector, ThreadPolicy>::attach(node_sptr_t node, const detail::slot_position position) const
  -> connection
{
  auto handle = connection{detail::node_ptr<detail::connection_node>{node}};

  // Released after the lock: dropping the last reference to a list is cheap,
  // but there is no reason to do it while other threads wait.
  auto replaced = list_sptr_t{};
  try
  {
    const auto lock = std::scoped_lock{mutex_};
    replaced = insert(std::move(node), position);
  }
  catch(...)
  {
    // The slot never made it into the list, so nothing else would ever
    // disconnect it, and its callable would live for good.
    handle.disconnect();
    throw;
  }
  return handle;
}

///
///
template<typename R, typename... Args, typename Collector, thread_policy_c ThreadPolicy>
  requires detail::sig_parameters_c<Collector, ThreadPolicy, R, Args...>
auto sig<R(Args...), Collector, ThreadPolicy>::insert(node_sptr_t node, const detail::slot_position position) const
  -> list_sptr_t
{
  // The list is sorted by group, so the slot goes before the first entry that
  // does not belong ahead of it: a later group, or for at_front the same one.
  const auto ahead = [position](const list_t::entry& entry) -> bool
  { return position.where == placement::front ? entry.group < position.group : entry.group <= position.group; };

  if(slots_ && slots_->unique())
  {
    // Nobody else can see the list, so it is changed where it is. Erasing
    // cannot throw, and a throwing insert leaves the list as it was.
    auto& entries = slots_->entries();
    std::erase_if(entries, disconnected);
    entries.insert(std::ranges::find_if_not(entries, ahead), {std::move(node), position.group});
    return {};
  }

  auto entries = typename list_t::entries_t{};
  if(slots_)
  {
    entries.reserve(slots_->entries().size() + 1);
    std::ranges::copy_if(slots_->entries(), std::back_inserter(entries), std::not_fn(disconnected));
  }
  entries.insert(std::ranges::find_if_not(entries, ahead), {std::move(node), position.group});
  return std::exchange(slots_, list_t::make(std::move(entries)));
}

///
///
template<typename R, typename... Args, typename Collector, thread_policy_c ThreadPolicy>
  requires detail::sig_parameters_c<Collector, ThreadPolicy, R, Args...>
auto sig<R(Args...), Collector, ThreadPolicy>::disconnected(const list_t::entry& entry) -> bool
{
  return !entry.node->connected();
}

///
///
template<typename R, typename... Args, typename Collector, thread_policy_c ThreadPolicy>
  requires detail::sig_parameters_c<Collector, ThreadPolicy, R, Args...>
auto sig<R(Args...), Collector, ThreadPolicy>::take() noexcept -> list_sptr_t
{
  // A std::mutex that cannot be locked throws std::system_error, which only
  // happens on a broken system. This is noexcept because a move and a dtor
  // have to be, so that would end the program here rather than later.
  const auto lock = std::scoped_lock{mutex_};
  return std::exchange(slots_, {});
}

///
///
template<typename R, typename... Args, typename Collector, thread_policy_c ThreadPolicy>
  requires detail::sig_parameters_c<Collector, ThreadPolicy, R, Args...>
auto sig<R(Args...), Collector, ThreadPolicy>::disconnect_each(const list_sptr_t& list) noexcept -> void
{
  if(list)
  {
    // Every slot is closed before any is released, because releasing runs
    // destructors of the user's, and an emission on another thread must not
    // reach a later slot of this signal while one of them runs.
    for(const auto& entry : list->entries())
    {
      entry.node->close();
    }
    for(const auto& entry : list->entries())
    {
      entry.node->release();
    }
  }
}

///
///
template<typename R, typename... Args, typename Collector, thread_policy_c ThreadPolicy>
  requires detail::sig_parameters_c<Collector, ThreadPolicy, R, Args...>
auto sig<R(Args...), Collector, ThreadPolicy>::snapshot() const -> list_sptr_t
{
  const auto lock = std::scoped_lock{mutex_};
  return slots_;
}

///
///
template<typename R, typename... Args, typename Collector, thread_policy_c ThreadPolicy>
  requires detail::sig_parameters_c<Collector, ThreadPolicy, R, Args...>
auto sig<R(Args...), Collector, ThreadPolicy>::pruned_snapshot() -> list_sptr_t
{
  const auto lock = std::scoped_lock{mutex_};

  // Only a list nobody else refers to may change in place; a shared one is
  // left to a later emission or connect(). Dropping an entry runs no code of
  // the user's: whoever disconnected the slot destroys its callable, so what
  // goes here is bookkeeping alone, and the lock is not held over user code.
  if(slots_ && slots_->unique())
  {
    std::erase_if(slots_->entries(), disconnected);
  }
  return slots_;
}

} // namespace arude::sigslot
