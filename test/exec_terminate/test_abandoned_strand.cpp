///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// An arude::exec::strand destroyed where it cannot wait for its work, which
/// has to end the process: with work still in its queue, or from work running
/// on it. As for an unjoined scope_owner, this is a program of its own, run
/// once per case with the case named on the command line; a terminate handler
/// turns the expected std::terminate() into a clean exit, and CTest checks the
/// report on stderr. Reaching the end of main() means the check did not fire,
/// and fails.
///

#include "arude/exec/strand.hpp"
#include "arude/exec/thread_pool.hpp"

#include <stdexec/execution.hpp>

#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <memory>
#include <print>
#include <span>
#include <string_view>
#include <tuple>

namespace
{

///
/// The expected end: std::terminate() from the strand's dtor.
///
[[noreturn]] auto expected_terminate() -> void
{
  std::println(stderr, "test: terminate reached, as expected.");
  std::_Exit(EXIT_SUCCESS);
}

///
/// Destroys a strand while one operation holds its only slot and another
/// waits behind it.
///
auto destroy_with_queued_work() -> void
{
  auto pool = arude::exec::thread_pool{1};
  auto serial = std::make_unique<arude::exec::strand>();
  auto scope = stdexec::counting_scope{};
  auto entered = std::atomic<bool>{false};
  auto release = std::atomic<bool>{false};

  stdexec::spawn(
    stdexec::schedule(serial->scheduler(pool.scheduler())) | stdexec::then(
                                                               [&entered, &release]() noexcept -> void
                                                               {
                                                                 entered = true;
                                                                 entered.notify_all();
                                                                 release.wait(false);
                                                               }),
    scope.get_token());
  entered.wait(false);
  stdexec::spawn(stdexec::schedule(serial->scheduler(pool.scheduler())), scope.get_token());

  serial = nullptr;
}

///
/// Destroys a strand from the work running in its slot.
///
auto destroy_from_own_work() -> void
{
  auto serial = std::make_unique<arude::exec::strand>();
  auto scheduler = serial->scheduler(stdexec::inline_scheduler{});
  std::ignore = stdexec::sync_wait(
    stdexec::schedule(scheduler) | stdexec::then([&serial]() noexcept -> void { serial = nullptr; }));
}

///
/// Runs one case, which should not return.
/// \param which The case: queued or own_work.
/// \return EXIT_FAILURE, if it does.
///
auto run(const std::string_view which) -> int
{
  if(which == "queued")
  {
    destroy_with_queued_work();
  }
  else if(which == "own_work")
  {
    destroy_from_own_work();
  }
  else
  {
    std::println(stderr, "test: name a case: queued or own_work.");
    return EXIT_FAILURE;
  }

  std::println(stderr, "test: the strand was destroyed without ending the process.");
  return EXIT_FAILURE;
}

} // namespace

auto main(const int argc, const char* const argv[]) -> int
{
  std::set_terminate(&expected_terminate);
  const auto args = std::span{argv, static_cast<std::size_t>(argc)};
  try
  {
    return run(args.size() > 1 ? std::string_view{args[1]} : std::string_view{});
  }
  catch(...)
  {
    // The pool could not be set up, or the report not written; the check was
    // never reached.
    return EXIT_FAILURE;
  }
}
