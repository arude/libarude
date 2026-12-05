///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::exec::joining_scope: stopping, joining, and doing both on the way
/// out.
///

#include "arude/exec/joining_scope.hpp"
#include "arude/exec/thread_pool.hpp"

#include <catch2/catch_test_macros.hpp>
#include <stdexec/execution.hpp>

#include <atomic>
#include <memory>
#include <thread>

namespace
{

using arude::exec::joining_scope;
using arude::exec::thread_pool;

///
/// Spawns a task that occupies a worker until the scope's stop is requested,
/// and waits until it has started.
///
auto spawn_until_stopped(thread_pool& pool, joining_scope& scope, std::atomic<bool>& released) -> void
{
  // Shared with the task rather than on this frame: the task may still be in
  // notify_all() after wait() below has seen the store and returned.
  const auto entered = std::make_shared<std::atomic<bool>>(false);
  stdexec::spawn(
    stdexec::starts_on(
      pool.scheduler(),
      stdexec::read_env(stdexec::get_stop_token) | stdexec::then(
                                                     [entered, &released](const auto token) noexcept -> void
                                                     {
                                                       *entered = true;
                                                       entered->notify_all();
                                                       while(!token.stop_requested())
                                                       {
                                                         std::this_thread::yield();
                                                       }
                                                       released = true;
                                                     })),
    scope.token());
  entered->wait(false);
}

///
/// Spawns a task that records whether it ran or was stopped.
///
auto spawn_recorded(thread_pool& pool, joining_scope& scope, std::atomic<bool>& ran, std::atomic<bool>& stopped) -> void
{
  stdexec::spawn(
    stdexec::schedule(pool.scheduler()) |
      stdexec::then([&ran] noexcept -> void { ran = true; }) |
      stdexec::upon_stopped([&stopped] noexcept -> void { stopped = true; }),
    scope.token());
}

} // namespace

TEST_CASE("A joining scope stops and joins its work when destroyed", "[exec][joining_scope]")
{
  auto pool = thread_pool{1};
  auto released = std::atomic<bool>{false};
  auto ran = std::atomic<bool>{false};
  auto stopped = std::atomic<bool>{false};
  {
    auto scope = joining_scope{};
    spawn_until_stopped(pool, scope, released);
    spawn_recorded(pool, scope, ran, stopped);
  }
  CHECK(released);
  CHECK_FALSE(ran);
  CHECK(stopped);
}

TEST_CASE("Joining a joining scope waits for its work without stopping it", "[exec][joining_scope]")
{
  auto pool = thread_pool{1};
  auto scope = joining_scope{};
  auto ran = std::atomic<bool>{false};
  auto stopped = std::atomic<bool>{false};
  spawn_recorded(pool, scope, ran, stopped);

  CHECK_FALSE(scope.is_joined());
  scope.join();
  CHECK(scope.is_joined());
  CHECK(ran);
  CHECK_FALSE(stopped);
  scope.join();

  // Joined, it takes nothing more.
  auto ran_after = std::atomic<bool>{false};
  auto stopped_after = std::atomic<bool>{false};
  spawn_recorded(pool, scope, ran_after, stopped_after);
  scope.join();
  CHECK_FALSE(ran_after);
  CHECK_FALSE(stopped_after);
}

TEST_CASE("A joining scope is stopped and then joined on request", "[exec][joining_scope]")
{
  auto pool = thread_pool{1};
  auto scope = joining_scope{};
  auto released = std::atomic<bool>{false};
  auto ran = std::atomic<bool>{false};
  auto stopped = std::atomic<bool>{false};
  spawn_until_stopped(pool, scope, released);
  spawn_recorded(pool, scope, ran, stopped);

  scope.request_stop();
  scope.join();
  CHECK(released);
  CHECK_FALSE(ran);
  CHECK(stopped);
}

TEST_CASE("A joining scope's stop can be requested without joining", "[exec][joining_scope]")
{
  auto pool = thread_pool{1};
  auto scope = joining_scope{};
  auto released = std::atomic<bool>{false};
  spawn_until_stopped(pool, scope, released);

  scope.request_stop();
  while(!released)
  {
    std::this_thread::yield();
  }
  CHECK_FALSE(scope.is_joined());

  // Still open, but whatever arrives now starts out stopped.
  auto ran = std::atomic<bool>{false};
  auto stopped = std::atomic<bool>{false};
  spawn_recorded(pool, scope, ran, stopped);
  scope.join();
  CHECK_FALSE(ran);
  CHECK(stopped);
}
