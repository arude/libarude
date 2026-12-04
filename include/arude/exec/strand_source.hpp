///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/exec/priority.hpp"
#include "arude/exec/scheduler_source.hpp"
#include "arude/exec/strand.hpp"

#include <concepts>
#include <cstddef>
#include <source_location>
#include <utility>

// NOLINTNEXTLINE(readability-identifier-naming): the suffix is what keeps the name out of a client's ADL set.
namespace arude::exec::strand_source_ // Protection from unintended ADL.
{

///
/// A source whose schedulers run within the limit of one strand of its own:
/// another source's schedulers, wrapped.
///
/// Given to arude::exec::scope_owner, it makes a class's queued work run
/// serialised, or no more than a given amount of it at once, at whichever
/// priority each piece is queued:
///
/// \code{.cpp}
/// class widget final : private arude::exec::scope_owner<widget, arude::exec::strand_source<>>
/// {
/// public:
///   widget() = default;                   // Serialised, on the process-wide context.
///   ~widget() { join_queued_work(); }
/// };
///
/// class loader final : private arude::exec::scope_owner<loader, arude::exec::strand_source<>>
/// {
/// public:
///   loader() : scope_owner{std::in_place, 4} {} // Up to 4 at once.
///   ~loader() { join_queued_work(); }
/// };
/// \endcode
///
/// It cannot be moved, since it holds the strand, so a scope_owner builds it
/// in place.
///
/// \tparam TSource Where the schedulers wrapped come from: the process-wide
///         context by default, or a source_ref to a context or pool.
///
template<scheduler_source_c TSource = global_source>
class strand_source final
{
public: // Structors
  ///
  /// Ctor with a default-constructed source, which for global_source means
  /// the process-wide context.
  /// \param limit How many operations may run at once, at least 1.
  /// \param location The call site a failure reports. Left to its default.
  /// \throws arude::exception If limit is 0.
  ///
  explicit strand_source(std::size_t limit = 1, std::source_location location = std::source_location::current())
    requires std::default_initializable<TSource>;

  ///
  /// Ctor with a given source.
  /// \param source Where the schedulers wrapped come from.
  /// \param limit How many operations may run at once, at least 1.
  /// \param location The call site a failure reports. Left to its default.
  /// \throws arude::exception If limit is 0.
  ///
  explicit strand_source(
    TSource source, std::size_t limit = 1, std::source_location location = std::source_location::current());

public: // Methods
  ///
  /// A scheduler from the source, wrapped in the strand.
  /// \param prio The priority to queue at.
  /// \param location The call site a failure reports. Left to its default.
  /// \return The scheduler, valid as long as this source and the scheduler
  ///         wrapped are.
  /// \throws What the source throws: for global_source, arude::exception if
  ///         the process-wide context is not running.
  ///
  [[nodiscard]] auto scheduler(priority prio, std::source_location location = std::source_location::current()) -> auto;

  ///
  /// How many operations may run at once.
  /// \return The strand's limit.
  ///
  [[nodiscard]] auto limit() const -> std::size_t;

private: // Variables
  TSource source_;

  // After the source, so it is destroyed first: it waits for its slots, which
  // may still be on the source's threads.
  exec::strand strand_;
};

///
///
template<scheduler_source_c TSource>
strand_source<TSource>::strand_source(const std::size_t limit, const std::source_location location)
  requires std::default_initializable<TSource>
  : strand_{limit, location}
{
}

///
///
template<scheduler_source_c TSource>
strand_source<TSource>::strand_source(TSource source, const std::size_t limit, const std::source_location location)
  : source_{std::move(source)}
  , strand_{limit, location}
{
}

///
///
template<scheduler_source_c TSource>
auto strand_source<TSource>::scheduler(const priority prio, const std::source_location location) -> auto
{
  return strand_.scheduler(detail::scheduler_from(source_, prio, location));
}

///
///
template<scheduler_source_c TSource>
auto strand_source<TSource>::limit() const -> std::size_t
{
  return strand_.limit();
}

} // namespace arude::exec::strand_source_

namespace arude::exec
{

///
/// A source within one strand, under the name consumers use.
/// Declared one namespace deeper for the same reason as scope_owner and
/// global_source: as a scope_owner's template argument it would otherwise
/// bring arude::exec into the deriving class's ADL set.
///
/// \tparam TSource Where the schedulers wrapped come from.
/// \see arude::exec::strand_source_::strand_source
///
template<scheduler_source_c TSource = global_source>
// NOLINTNEXTLINE(readability-identifier-naming): a _t suffix would rename the type consumers name.
using strand_source = strand_source_::strand_source<TSource>;

} // namespace arude::exec
