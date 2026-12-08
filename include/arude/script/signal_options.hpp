///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The options module_builder::signal() takes: wait, coalesce, emittable,
/// timeout and no_timeout.
///
#pragma once

#include <chrono>

namespace arude::script
{

///
/// The type of wait.
///
struct wait_t final
{};

///
/// Makes the sender of a void signal wait until the Lua callbacks have run,
/// or the timeout has passed. A signal with a result always waits.
///
inline constexpr auto wait = wait_t{};

///
/// The type of coalesce.
///
struct coalesce_t final
{};

///
/// Keeps only the latest emission of a void signal while its callbacks have
/// not yet run, for a signal that fires faster than scripts need to hear it,
/// such as a position. Cannot be combined with wait.
///
inline constexpr auto coalesce = coalesce_t{};

///
/// The type of emittable.
///
struct emittable_t final
{};

///
/// Lets scripts emit the signal with sig:emit(...), which emits the C++
/// signal itself, so its C++ slots run as well.
///
inline constexpr auto emittable = emittable_t{};

///
/// How long a waiting sender waits for the Lua callbacks.
///
class timeout final
{
public: // Structors
  ///
  /// Ctor.
  /// \param limit How long; zero gives up at once.
  ///
  constexpr explicit timeout(std::chrono::milliseconds limit);

public: // Methods
  ///
  /// \return How long.
  ///
  [[nodiscard]] constexpr auto limit() const -> std::chrono::milliseconds;

private: // Variables
  std::chrono::milliseconds limit_;
};

///
/// The type of no_timeout.
///
struct no_timeout_t final
{};

///
/// Makes a waiting sender wait for the Lua callbacks however long they take.
/// Only for a sender that can afford it: one stuck script then holds it up.
///
inline constexpr auto no_timeout = no_timeout_t{};

///
/// How long a waiting sender waits when no timeout is given.
///
inline constexpr auto default_signal_timeout = std::chrono::milliseconds{1000};

///
///
constexpr timeout::timeout(const std::chrono::milliseconds limit)
  : limit_{limit}
{
}

///
///
constexpr auto timeout::limit() const -> std::chrono::milliseconds
{
  return limit_;
}

} // namespace arude::script
