///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The thread policies a signal is built with, and the one it gets by default.
///
#pragma once

#include <atomic>
#include <concepts>
#include <cstddef>
#include <mutex>

namespace arude::sigslot
{

///
/// What a signal asks of its thread policy.
/// A policy supplies a counter type and a mutex type, and the operations on a
/// counter as static member functions. Every count and flag a signal keeps is
/// one of these counters, so the policy alone decides whether they are atomic;
/// the signal never asks.
///
/// A user-supplied policy is supported. It must give the guarantees the two
/// below give: multi_thread's operations are what a signal shared between
/// threads relies on, and a weaker policy makes such a signal racy.
///
/// | Member | Meaning |
/// | ------ | ------- |
/// | counter_t | A count, constructible from its initial std::size_t value. |
/// | mutex_t | Default constructible, with lock() and unlock(). |
/// | load(c) | The current value. |
/// | exchange(c, v) | Stores v and returns the previous value. |
/// | increment(c) | Adds one. |
/// | decrement(c) | Subtracts one and returns the new value. Never called at zero. |
/// | increment_if_nonzero(c) | Adds one unless the value is zero; true if it did. |
/// | decrement_if_nonzero(c) | Subtracts one unless the value is zero; true if it did. |
///
/// \tparam T The policy to check.
///
template<typename T>
concept thread_policy_c = std::constructible_from<typename T::counter_t, std::size_t> &&
                          std::default_initializable<typename T::mutex_t> &&
                          requires(
                            typename T::counter_t& counter,
                            const typename T::counter_t& const_counter,
                            typename T::mutex_t& mutex,
                            std::size_t value) {
                            { T::load(const_counter) } -> std::same_as<std::size_t>;
                            { T::exchange(counter, value) } -> std::same_as<std::size_t>;
                            { T::increment(counter) } -> std::same_as<void>;
                            { T::decrement(counter) } -> std::same_as<std::size_t>;
                            { T::increment_if_nonzero(counter) } -> std::same_as<bool>;
                            { T::decrement_if_nonzero(counter) } -> std::same_as<bool>;
                            mutex.lock();
                            mutex.unlock();
                          };

namespace detail
{

///
/// A mutex that does nothing, for a signal that is never shared between threads.
///
class null_mutex final
{
public: // Methods
  ///
  /// Does nothing.
  ///
  auto lock() -> void {}

  ///
  /// Does nothing.
  ///
  auto unlock() -> void {}
};

} // namespace detail

///
/// Thread policy for a signal used from one thread at a time.
/// Counters are plain integers and the mutex does nothing, so a signal built
/// with it costs no atomic operation and no lock anywhere. Using such a signal,
/// or a connection to it, from two threads at once is a data race.
///
struct single_thread final
{
  ///
  /// A plain count.
  ///
  using counter_t = std::size_t;

  ///
  /// A mutex that does nothing.
  ///
  using mutex_t = detail::null_mutex;

  ///
  /// \param counter The counter to read.
  /// \return Its value.
  ///
  static auto load(const counter_t& counter) -> std::size_t;

  ///
  /// \param counter The counter to write.
  /// \param value The value to store.
  /// \return The value it held before.
  ///
  static auto exchange(counter_t& counter, std::size_t value) -> std::size_t;

  ///
  /// \param counter The counter to add one to.
  ///
  static auto increment(counter_t& counter) -> void;

  ///
  /// \param counter The counter to subtract one from, which must not be zero.
  /// \return The value after subtracting.
  ///
  static auto decrement(counter_t& counter) -> std::size_t;

  ///
  /// \param counter The counter to add one to unless it is zero.
  /// \return Whether it was incremented.
  ///
  static auto increment_if_nonzero(counter_t& counter) -> bool;

  ///
  /// \param counter The counter to subtract one from unless it is zero.
  /// \return Whether it was decremented.
  ///
  static auto decrement_if_nonzero(counter_t& counter) -> bool;
};

///
/// Thread policy for a signal shared between threads.
/// Counters are atomic and the mutex is a std::mutex, which is only ever held
/// to read or replace the slot list, never while a slot runs. Every read-modify-
/// write is acquire-release and every load acquires, so a disconnect or a block
/// that has returned is seen by any check that starts after it.
///
struct multi_thread final
{
  ///
  /// An atomic count.
  ///
  using counter_t = std::atomic<std::size_t>;

  ///
  /// A plain, non-recursive mutex. No slot runs while it is held, so
  /// re-entrancy never needs a recursive one.
  ///
  using mutex_t = std::mutex;

  ///
  /// \param counter The counter to read.
  /// \return Its value.
  ///
  static auto load(const counter_t& counter) -> std::size_t;

  ///
  /// \param counter The counter to write.
  /// \param value The value to store.
  /// \return The value it held before.
  ///
  static auto exchange(counter_t& counter, std::size_t value) -> std::size_t;

  ///
  /// \param counter The counter to add one to.
  ///
  static auto increment(counter_t& counter) -> void;

  ///
  /// \param counter The counter to subtract one from, which must not be zero.
  /// \return The value after subtracting.
  ///
  static auto decrement(counter_t& counter) -> std::size_t;

  ///
  /// \param counter The counter to add one to unless it is zero.
  /// \return Whether it was incremented.
  ///
  static auto increment_if_nonzero(counter_t& counter) -> bool;

  ///
  /// \param counter The counter to subtract one from unless it is zero.
  /// \return Whether it was decremented.
  ///
  static auto decrement_if_nonzero(counter_t& counter) -> bool;
};

#if (defined ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT)

///
/// The thread policy a signal gets when none is named: single_thread, because
/// the build defines ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT.
///
using default_thread_policy_t = single_thread;

#else

///
/// The thread policy a signal gets when none is named: multi_thread. A build
/// that defines ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT gets single_thread instead.
///
/// The definition comes from the CMake option of the same name, which puts it
/// on the library and on everything linking it. It cannot be set per
/// translation unit: a class holding a sig would then have two layouts in one
/// program, so a mismatch fails to link, as described in the detail namespace
/// below.
///
using default_thread_policy_t = multi_thread;

#endif // #if (defined ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT)

namespace detail
{

// The default thread policy is part of the type of every sig that does not
// name one, so a translation unit built with a different default from the rest
// of the program sees a different layout for any class holding such a sig. No
// compiler or linker notices that on its own. So each setting declares a symbol
// of its own, src/sigslot/thread_policy.cpp defines the one the library was
// built with, and every translation unit including this header refers to the
// one it was built with: a mismatch fails to link, naming the symbol.
//
// MSVC has no attribute that keeps an unread variable, so there the check is
// detect_mismatch, which the linker compares across every object file it
// links and reports by name. That only works if the library's object is among
// them, and from a static library the linker takes only objects something
// refers to, which sigslot, being header-only, never does. So the header also
// tells the linker to include the symbol, which pulls the object in, and fails
// as an unresolved symbol by itself if the library defines the other one. The
// symbols have C linkage so that the name the linker is given is predictable;
// 32-bit x86 prefixes an underscore.
//
// Elsewhere the two references are named after their setting rather than
// sharing one name. An inline variable is a COMDAT, and with one name the
// linker keeps whichever translation unit's copy it meets first and discards
// the other, reference and all: a mismatch would then link or not depending
// on the order of the objects on the command line.

#if (defined ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT)

///
/// Defined by the library only when it was built with ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT.
///
extern "C" const int arude_sigslot_built_with_single_thread_default;

  #if (defined _MSC_VER)
    #pragma detect_mismatch("arude_sigslot_single_thread_default", "defined")
    #if (defined _M_IX86)
      #pragma comment(linker, "/include:_arude_sigslot_built_with_single_thread_default")
    #else
      #pragma comment(linker, "/include:arude_sigslot_built_with_single_thread_default")
    #endif // #if (defined _M_IX86)
  #else

///
/// Refers to the library's definition, so a library built otherwise fails to link.
/// Emitted although nothing reads it, which is what makes the reference.
///
[[maybe_unused, gnu::used, gnu::retain]] inline constexpr const int* sigslot_single_thread_default_check =
  &arude_sigslot_built_with_single_thread_default;

  #endif // #if (defined _MSC_VER)

#else

///
/// Defined by the library only when it was built without ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT.
///
extern "C" const int arude_sigslot_built_without_single_thread_default;

  #if (defined _MSC_VER)
    #pragma detect_mismatch("arude_sigslot_single_thread_default", "undefined")
    #if (defined _M_IX86)
      #pragma comment(linker, "/include:_arude_sigslot_built_without_single_thread_default")
    #else
      #pragma comment(linker, "/include:arude_sigslot_built_without_single_thread_default")
    #endif // #if (defined _M_IX86)
  #else

///
/// Refers to the library's definition, so a library built otherwise fails to link.
/// Emitted although nothing reads it, which is what makes the reference.
///
[[maybe_unused, gnu::used, gnu::retain]] inline constexpr const int* sigslot_multi_thread_default_check =
  &arude_sigslot_built_without_single_thread_default;

  #endif // #if (defined _MSC_VER)

#endif // #if (defined ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT)

} // namespace detail

///
///
inline auto single_thread::load(const counter_t& counter) -> std::size_t
{
  return counter;
}

///
///
inline auto single_thread::exchange(counter_t& counter, const std::size_t value) -> std::size_t
{
  const auto previous = counter;
  counter = value;
  return previous;
}

///
///
inline auto single_thread::increment(counter_t& counter) -> void
{
  ++counter;
}

///
///
inline auto single_thread::decrement(counter_t& counter) -> std::size_t
{
  return --counter;
}

///
///
inline auto single_thread::increment_if_nonzero(counter_t& counter) -> bool
{
  if(counter == 0)
  {
    return false;
  }
  ++counter;
  return true;
}

///
///
inline auto single_thread::decrement_if_nonzero(counter_t& counter) -> bool
{
  if(counter == 0)
  {
    return false;
  }
  --counter;
  return true;
}

///
///
inline auto multi_thread::load(const counter_t& counter) -> std::size_t
{
  return counter.load(std::memory_order_acquire);
}

///
///
inline auto multi_thread::exchange(counter_t& counter, const std::size_t value) -> std::size_t
{
  return counter.exchange(value, std::memory_order_acq_rel);
}

///
///
inline auto multi_thread::increment(counter_t& counter) -> void
{
  counter.fetch_add(1, std::memory_order_acq_rel);
}

///
///
inline auto multi_thread::decrement(counter_t& counter) -> std::size_t
{
  return counter.fetch_sub(1, std::memory_order_acq_rel) - 1;
}

///
///
inline auto multi_thread::increment_if_nonzero(counter_t& counter) -> bool
{
  auto value = counter.load(std::memory_order_relaxed);
  while(value != 0)
  {
    if(counter.compare_exchange_weak(value, value + 1, std::memory_order_acq_rel, std::memory_order_relaxed))
    {
      return true;
    }
  }
  return false;
}

///
///
inline auto multi_thread::decrement_if_nonzero(counter_t& counter) -> bool
{
  auto value = counter.load(std::memory_order_relaxed);
  while(value != 0)
  {
    if(counter.compare_exchange_weak(value, value - 1, std::memory_order_acq_rel, std::memory_order_relaxed))
    {
      return true;
    }
  }
  return false;
}

} // namespace arude::sigslot
