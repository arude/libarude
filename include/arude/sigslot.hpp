///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

///
/// Umbrella header for libarude's signals and slots.
///
/// ```cpp
/// namespace ss = arude::sigslot;
///
/// ss::sig<void(int)> changed;                         // Multi-threaded unless the build says otherwise.
/// ss::sig<int(int), ss::sum, ss::single_thread> total; // A collector and a thread policy of one's choosing.
///
/// const auto scoped = ss::scoped_connection{changed.connect([](int value) -> void { std::println("{}", value); })};
/// changed(42);
/// ```
///
/// - arude/sigslot/sig.hpp: the signal.
/// - arude/sigslot/connection.hpp, scoped_connection.hpp, scoped_block.hpp:
///   handles to a connected slot.
/// - arude/sigslot/collector.hpp: what an emission returns.
/// - arude/sigslot/group.hpp: where a slot goes in the call order.
/// - arude/sigslot/thread_policy.hpp: single_thread, multi_thread, and the
///   default, which the ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT build option sets.
///

// IWYU pragma: begin_exports
#include "arude/sigslot/collector.hpp"
#include "arude/sigslot/connection.hpp"
#include "arude/sigslot/group.hpp"
#include "arude/sigslot/scoped_block.hpp"
#include "arude/sigslot/scoped_connection.hpp"
#include "arude/sigslot/sig.hpp"
#include "arude/sigslot/thread_policy.hpp"
#include "arude/sigslot/void_result.hpp"
// IWYU pragma: end_exports

///
/// Signals and slots: arude::sigslot::sig and what goes with it.
///
namespace arude::sigslot
{

}
