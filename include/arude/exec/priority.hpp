///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include <cstdint>

namespace arude::exec
{

///
/// The priority work is queued at on an arude::exec::thread_pool.
///
/// Both priorities run on the same threads. Normal work is taken first, while
/// low work is taken when no normal work is left, and also at regular
/// intervals regardless, so that a steady stream of normal work cannot starve
/// it. \see arude::exec::thread_pool for the exact rule.
///
enum class priority : std::uint8_t
{
  normal, ///< Queued on the workers' own queues, and stolen between them.
  low     ///< Queued on the one queue all workers share.
};

} // namespace arude::exec
