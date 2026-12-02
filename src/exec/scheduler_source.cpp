///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "arude/exec/scheduler_source.hpp"
#include "arude/exec/exec.hpp"
#include "arude/exec/pool_scheduler.hpp"
#include "arude/exec/priority.hpp"

#include <source_location>

namespace arude::exec
{

///
///
auto global_source_::global_source::scheduler(const priority prio, const std::source_location location)
  -> pool_scheduler
{
  return exec::scheduler(prio, location);
}

} // namespace arude::exec
