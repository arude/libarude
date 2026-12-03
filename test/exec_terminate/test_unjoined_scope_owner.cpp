///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// An arude::exec::scope_owner whose deriving class forgets join_queued_work()
/// in its dtor, which has to end the process. Catch2 cannot test that a
/// process ends, so this is a program of its own rather than a test case:
/// a terminate handler turns the expected std::terminate() into a clean exit,
/// and CTest checks that the report naming the class reached stderr. Reaching
/// the end of main() means the check did not fire, and fails.
///

#include "arude/exec/context.hpp"
#include "arude/exec/scheduler_source.hpp"
#include "arude/exec/scope_owner.hpp"

#include <cstdio> // IWYU pragma: keep; stderr, which include-cleaner does not credit to it.
#include <cstdlib>
#include <exception>
#include <print>

namespace
{

///
/// A class that queues work and forgets to join it in its dtor.
///
class forgetful final : private arude::exec::scope_owner<forgetful, arude::exec::source_ref<arude::exec::context>>
{
public:
  ///
  /// Ctor.
  /// \param ctx The context to queue on.
  ///
  explicit forgetful(arude::exec::context& ctx);

  ///
  /// Queues one piece of work, so the scope has been used.
  ///
  auto poke() -> void;
};

///
///
forgetful::forgetful(arude::exec::context& ctx)
  : scope_owner{arude::exec::source_ref{ctx}}
{
}

///
///
auto forgetful::poke() -> void
{
  queue([]() noexcept -> void {});
}

///
/// The expected end: std::terminate() from scope_owner's dtor.
///
[[noreturn]] auto expected_terminate() -> void
{
  std::println(stderr, "test: terminate reached, as expected.");
  std::_Exit(EXIT_SUCCESS);
}

///
/// Destroys a forgetful owner, which should not return.
/// \return EXIT_FAILURE, if it does.
///
auto run() -> int
{
  auto ctx = arude::exec::context{1};
  {
    auto owner = forgetful{ctx};
    owner.poke();
  }

  std::println(stderr, "test: a scope_owner destroyed without join_queued_work() did not terminate.");
  return EXIT_FAILURE;
}

} // namespace

auto main() -> int
{
  std::set_terminate(&expected_terminate);
  try
  {
    return run();
  }
  catch(...)
  {
    // The context could not be set up; the check was never reached.
    return EXIT_FAILURE;
  }
}
