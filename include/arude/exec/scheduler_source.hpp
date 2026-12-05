///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Where arude::exec::scope_owner gets its schedulers from: the concept
/// arude::exec::scheduler_source_c, arude::exec::global_source, which asks the
/// process-wide context, and arude::exec::source_ref, which asks one held
/// elsewhere.
///
#pragma once

#include "arude/exec/pool_scheduler.hpp"
#include "arude/exec/priority.hpp"

#include <stdexec/execution.hpp>

#include <source_location>

namespace arude::exec
{

///
/// Something that hands out a scheduler for each priority.
///
/// arude::exec::thread_pool and arude::exec::context are sources; so are
/// global_source and source_ref, which are what a scope_owner usually holds.
///
/// \tparam T The candidate.
///
template<typename T>
concept scheduler_source_c = requires(T& source, priority prio) {
  { source.scheduler(prio) } -> stdexec::scheduler;
};

} // namespace arude::exec

namespace arude::exec::detail
{

///
/// A scheduler from a source, handing the source the call site where it
/// takes one, as global_source does.
/// \param source The source.
/// \param prio The priority to queue at.
/// \param location The call site a failure reports.
/// \return Whatever the source returns.
/// \throws What the source throws.
///
[[nodiscard]] auto scheduler_from(scheduler_source_c auto& source, priority prio, std::source_location location)
  -> decltype(auto);

} // namespace arude::exec::detail

namespace arude::exec
{

// NOLINTNEXTLINE(readability-identifier-naming): the suffix is what keeps the name out of a client's ADL set.
namespace global_source_ // Protection from unintended ADL.
{

///
/// The process-wide context in arude/exec/exec.hpp, as a source.
///
/// It holds nothing and looks the context up on every call, so a source made
/// before the context was last restarted still reaches the running one.
///
class global_source final
{
public:
  ///
  /// A scheduler of the running process-wide context.
  /// \param prio The priority to queue at.
  /// \param location The call site a failure reports. Left to its default.
  /// \return The scheduler.
  /// \throws arude::exception If the context is not running.
  ///
  [[nodiscard]] static auto scheduler(priority prio, std::source_location location = std::source_location::current())
    -> pool_scheduler;
};

} // namespace global_source_

///
/// The process-wide context as a source, under the name consumers use.
/// Declared one namespace deeper for the same reason as scope_owner: it is
/// scope_owner's default template argument, and so would otherwise bring
/// arude::exec into every deriving class's ADL set all the same.
///
/// \see arude::exec::global_source_::global_source
///
// A _t suffix would rename the type consumers name, and an alias is what Doxygen documents, where a
// using-declaration would leave the name consumers use without a page.
// NOLINTNEXTLINE(readability-identifier-naming,readability-redundant-qualified-alias)
using global_source = global_source_::global_source;

///
/// A source held elsewhere, by reference: a context or pool that a class was
/// given rather than owns.
///
/// \code{.cpp}
/// auto ctx = arude::exec::context{2};
/// auto source = arude::exec::source_ref{ctx};
/// \endcode
///
/// \tparam T The source referred to, which must outlive this.
///
template<scheduler_source_c T>
class source_ref final
{
public: // Structors
  ///
  /// Ctor.
  /// \param source The source, which must outlive this and every copy of it.
  ///
  explicit source_ref(T& source);

public: // Methods
  ///
  /// A scheduler of the source referred to.
  /// \param prio The priority to queue at.
  /// \return Whatever the source returns.
  ///
  [[nodiscard]] auto scheduler(priority prio) const -> decltype(auto);

private: // Variables
  T* source_;
};

} // namespace arude::exec

namespace arude::exec::detail
{

///
///
auto scheduler_from(scheduler_source_c auto& source, const priority prio, const std::source_location location)
  -> decltype(auto)
{
  if constexpr(requires { source.scheduler(prio, location); })
  {
    return source.scheduler(prio, location);
  }
  else
  {
    return source.scheduler(prio);
  }
}

} // namespace arude::exec::detail

namespace arude::exec
{

///
///
template<scheduler_source_c T>
source_ref<T>::source_ref(T& source)
  : source_{&source}
{
}

///
///
template<scheduler_source_c T>
auto source_ref<T>::scheduler(const priority prio) const -> decltype(auto)
{
  return source_->scheduler(prio);
}

} // namespace arude::exec
