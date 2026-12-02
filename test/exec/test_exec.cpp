///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The process-wide context in arude/exec/exec.hpp, started and shut down
/// restartably. Every test leaves it shut down, as it found it. A shutdown
/// with shutdown_kind::final cannot be undone within a process, so it is
/// tested in an executable of its own, test/exec_final.
///

#include "arude/exception.hpp"
#include "arude/exec/exec.hpp"
#include "arude/exec/priority.hpp"

#include <catch2/catch_test_macros.hpp>
#include <stdexec/execution.hpp>

#include <atomic>
#include <thread>
#include <tuple>
#include <utility>

namespace
{

///
/// Shuts the global context down when a test ends, however it ends.
///
class shutdown_guard final
{
public:
  shutdown_guard() = default;
  ~shutdown_guard() noexcept;
  shutdown_guard(const shutdown_guard&) = delete;
  shutdown_guard(shutdown_guard&&) = delete;
  auto operator=(const shutdown_guard&) -> shutdown_guard& = delete;
  auto operator=(shutdown_guard&&) -> shutdown_guard& = delete;
};

///
///
shutdown_guard::~shutdown_guard() noexcept
{
  arude::exec::shutdown();
}

} // namespace

TEST_CASE("The global context answers nothing until it is started", "[exec][global]")
{
  REQUIRE_FALSE(arude::exec::is_running());
  REQUIRE_THROWS_AS(arude::exec::scheduler(), arude::exception_base);
  REQUIRE_THROWS_AS(arude::exec::scope_token(), arude::exception_base);
  REQUIRE_NOTHROW(arude::exec::shutdown());
}

TEST_CASE("The global context runs work and can be started again", "[exec][global]")
{
  const auto guard = shutdown_guard{};
  for(auto round = 0; round < 2; ++round)
  {
    arude::exec::start(2);
    REQUIRE(arude::exec::is_running());

    auto ran = std::atomic<bool>{false};
    auto future = stdexec::spawn_future(
      stdexec::schedule(arude::exec::scheduler(arude::exec::priority::low)) |
        stdexec::then([&ran]() noexcept -> void { ran = true; }),
      arude::exec::scope_token());
    std::ignore = stdexec::sync_wait(std::move(future));
    CHECK(ran);

    arude::exec::shutdown();
    CHECK_FALSE(arude::exec::is_running());
  }
}

TEST_CASE("The global context cannot be started twice", "[exec][global]")
{
  const auto guard = shutdown_guard{};
  arude::exec::start(1);
  REQUIRE_THROWS_AS(arude::exec::start(1), arude::exception_base);
  CHECK(arude::exec::is_running());
}

TEST_CASE("The global context takes zero threads as one", "[exec][global]")
{
  const auto guard = shutdown_guard{};
  arude::exec::start(0);
  const auto result =
    stdexec::sync_wait(stdexec::schedule(arude::exec::scheduler()) | stdexec::then([]() noexcept -> int { return 1; }));
  CHECK(result.has_value());
}

TEST_CASE("The global context refuses to shut down from its own threads", "[exec][global]")
{
  const auto guard = shutdown_guard{};
  arude::exec::start(1);
  auto threw = false;
  std::ignore = stdexec::sync_wait(
    stdexec::schedule(arude::exec::scheduler()) | stdexec::then(
                                                    [&threw]() -> void
                                                    {
                                                      try
                                                      {
                                                        arude::exec::shutdown();
                                                      }
                                                      catch(const arude::exception_base&)
                                                      {
                                                        threw = true;
                                                      }
                                                    }));
  CHECK(threw);
  CHECK(arude::exec::is_running());
}

TEST_CASE("Shutting the global context down stops the work in its scope", "[exec][global]")
{
  const auto guard = shutdown_guard{};
  arude::exec::start(1);

  // Occupies the only worker until the scope's stop is requested, which only
  // shutdown() can do, so the second task is still queued when it does.
  auto entered = std::atomic<bool>{false};
  auto released = std::atomic<bool>{false};
  stdexec::spawn(
    stdexec::starts_on(
      arude::exec::scheduler(),
      stdexec::read_env(stdexec::get_stop_token) | stdexec::then(
                                                     [&entered, &released](const auto token) noexcept -> void
                                                     {
                                                       entered = true;
                                                       entered.notify_all();
                                                       while(!token.stop_requested())
                                                       {
                                                         std::this_thread::yield();
                                                       }
                                                       released = true;
                                                     })),
    arude::exec::scope_token());
  entered.wait(false);

  auto ran = std::atomic<bool>{false};
  stdexec::spawn(
    stdexec::schedule(arude::exec::scheduler()) | stdexec::then([&ran]() noexcept -> void { ran = true; }),
    arude::exec::scope_token());
  arude::exec::shutdown();

  CHECK(released);
  CHECK_FALSE(ran);
}

TEST_CASE("A shutdown from a worker during the pool's teardown is refused", "[exec][global]")
{
  const auto guard = shutdown_guard{};
  arude::exec::start(1);

  // Work outside the global scope, which the scope's join does not wait for:
  // it is still running when the pool is torn down, and asks for a shutdown
  // then. Refused, it finishes; let through, it would wait for the teardown
  // that is waiting for it.
  auto own_scope = stdexec::counting_scope{};
  auto entered = std::atomic<bool>{false};
  auto threw = std::atomic<bool>{false};
  stdexec::spawn(
    stdexec::schedule(arude::exec::scheduler()) | stdexec::then(
                                                    [&entered, &threw]() noexcept -> void
                                                    {
                                                      entered = true;
                                                      entered.notify_all();
                                                      while(arude::exec::is_running())
                                                      {
                                                        std::this_thread::yield();
                                                      }
                                                      try
                                                      {
                                                        arude::exec::shutdown();
                                                      }
                                                      catch(const arude::exception_base&)
                                                      {
                                                        threw = true;
                                                      }
                                                    }),
    own_scope.get_token());
  entered.wait(false);

  arude::exec::shutdown();
  std::ignore = stdexec::sync_wait(own_scope.join());
  CHECK(threw);
}
