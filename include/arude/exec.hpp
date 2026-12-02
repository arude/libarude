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
/// Umbrella header for libarude's execution support, built on stdexec.
///
/// ```cpp
/// arude::exec::start(); // One thread per core.
///
/// stdexec::spawn(stdexec::schedule(arude::exec::scheduler(arude::exec::priority::low))
///                  | stdexec::then([]() noexcept -> void { tidy_up(); }),
///                arude::exec::scope_token());
///
/// arude::exec::shutdown(arude::exec::shutdown_kind::final); // Stops what is left, and waits.
/// ```
///
/// - arude/exec/exec.hpp: the process-wide context, started and shut down
///   explicitly.
/// - arude/exec/context.hpp: a pool and a scope, for a component that wants
///   its own rather than the process-wide one.
/// - arude/exec/thread_pool.hpp, pool_scheduler.hpp, priority.hpp: the work
///   stealing pool, and its schedulers at normal and low priority.
/// - arude/exec/pool_domain.hpp: what runs stdexec::bulk across the pool's
///   threads, rather than one after another.
/// - arude/exec/joining_scope.hpp: a counting scope that stops and joins
///   itself on destruction.
/// - arude/exec/scope_owner.hpp, scheduler_source.hpp: a base that queues a
///   class's work into a scope of its own, on an injected source of
///   schedulers.
/// - arude/exec/strand.hpp: a scheduler adaptor that limits how much of the
///   work scheduled through it runs at once; with a limit of 1, a strand that
///   serialises it.
/// - arude/exec/strand_source.hpp: a source of schedulers within one strand,
///   so that a scope_owner's work runs serialised.
///
/// \note stdexec declares a global namespace alias exec for its own
/// extensions. Within namespace arude, exec means arude::exec; a consumer with
/// using namespace arude at global scope finds exec ambiguous, and qualifies
/// it.
///
/// \note The arude module does not carry any of this: clang cannot yet compile
/// stdexec into a module (src/arude.cppm says more). A module consumer
/// includes this header beside its import.
///

// IWYU pragma: begin_exports
#include "arude/exec/context.hpp"
#include "arude/exec/exec.hpp"
#include "arude/exec/joining_scope.hpp"
#include "arude/exec/pool_domain.hpp"
#include "arude/exec/pool_scheduler.hpp"
#include "arude/exec/priority.hpp"
#include "arude/exec/scheduler_source.hpp"
#include "arude/exec/scope_owner.hpp"
#include "arude/exec/strand.hpp"
#include "arude/exec/strand_source.hpp"
#include "arude/exec/thread_pool.hpp"
// IWYU pragma: end_exports
