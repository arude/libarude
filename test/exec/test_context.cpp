///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::exec::context: spawning into its scope, and what shutdown() does to
/// work that is running, waiting, or arrives afterwards.
///

#include "arude/exception.hpp"
#include "arude/exec/context.hpp"
#include "arude/exec/priority.hpp"
#include "arude/exec/thread_pool.hpp"

#include <catch2/catch_test_macros.hpp>
#include <stdexec/execution.hpp>

#include <atomic>
#include <memory>
#include <thread>
#include <tuple>
#include <utility>

namespace
{

using arude::exec::context;
using arude::exec::priority;

///
/// Spawns a task into the context's scope that occupies a worker until the
/// scope's stop is requested, and waits until it has started.
///
/// The stop token the task reads is the scope's, so it is released by
/// shutdown() itself, at the moment the stop is requested, which makes the
/// order of what follows deterministic.
///
auto spawn_until_stopped(context& ctx, std::atomic<bool>& released) -> void
{
  // Shared with the task rather than on this frame: the task may still be in
  // notify_all() after wait() below has seen the store and returned.
  auto entered = std::make_shared<std::atomic<bool>>(false);
  stdexec::spawn(
    stdexec::starts_on(
      ctx.scheduler(),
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
    ctx.scope_token());
  entered->wait(false);
}

} // namespace

TEST_CASE("A context runs work spawned into its scope", "[exec][context]")
{
  auto ctx = context{2};
  auto future = stdexec::spawn_future(
    stdexec::schedule(ctx.scheduler(priority::low)) | stdexec::then([]() noexcept -> int { return 42; }),
    ctx.scope_token());
  const auto result = stdexec::sync_wait(std::move(future));
  REQUIRE(result.has_value());
  // NOLINTNEXTLINE(bugprone-unchecked-optional-access): the REQUIRE above checks it.
  CHECK(std::get<0>(*result) == 42);
}

TEST_CASE("Shutting a context down completes everything in its scope once", "[exec][context]")
{
  static constexpr auto task_count = 100;

  auto ctx = context{2};
  auto completed = std::atomic<int>{0};
  for(auto index = 0; index < task_count; ++index)
  {
    const auto prio = index % 2 == 0 ? priority::low : priority::normal;
    stdexec::spawn(
      stdexec::schedule(ctx.scheduler(prio)) |
        stdexec::then([&completed]() noexcept -> void { ++completed; }) |
        stdexec::upon_stopped([&completed]() noexcept -> void { ++completed; }),
      ctx.scope_token());
  }

  // Whatever had not started when shutdown() requested the stop completes
  // stopped, the rest normally; either way each completes, and before
  // shutdown() returns.
  ctx.shutdown();
  CHECK(completed == task_count);
}

TEST_CASE("Shutting a context down stops waiting work and waits for running work", "[exec][context]")
{
  auto ctx = context{1};
  auto released = std::atomic<bool>{false};
  auto ran = std::atomic<bool>{false};
  auto stopped = std::atomic<bool>{false};

  spawn_until_stopped(ctx, released);
  stdexec::spawn(
    stdexec::schedule(ctx.scheduler()) |
      stdexec::then([&ran]() noexcept -> void { ran = true; }) |
      stdexec::upon_stopped([&stopped]() noexcept -> void { stopped = true; }),
    ctx.scope_token());
  ctx.shutdown();

  CHECK(released);
  CHECK_FALSE(ran);
  CHECK(stopped);
}

TEST_CASE("A context that has shut down refuses new work but keeps its pool", "[exec][context]")
{
  auto ctx = context{1};
  ctx.shutdown();
  ctx.shutdown();

  auto ran = std::atomic<bool>{false};
  stdexec::spawn(
    stdexec::schedule(ctx.scheduler()) | stdexec::then([&ran]() noexcept -> void { ran = true; }), ctx.scope_token());
  const auto result = stdexec::sync_wait(
    stdexec::schedule(ctx.scheduler()) | stdexec::then([&ctx]() noexcept -> bool { return ctx.is_worker_thread(); }));

  CHECK_FALSE(ran);
  REQUIRE(result.has_value());
  // NOLINTNEXTLINE(bugprone-unchecked-optional-access): the REQUIRE above checks it.
  CHECK(std::get<0>(*result));
  CHECK(std::as_const(ctx).pool().thread_count() == 1);
}

TEST_CASE("A context refuses to shut down from its own threads", "[exec][context]")
{
  auto ctx = context{1};
  auto threw = false;
  std::ignore = stdexec::sync_wait(
    stdexec::schedule(ctx.scheduler()) | stdexec::then(
                                           [&ctx, &threw]() -> void
                                           {
                                             try
                                             {
                                               ctx.shutdown();
                                             }
                                             catch(const arude::exception_base&)
                                             {
                                               threw = true;
                                             }
                                           }));
  CHECK(threw);
}

TEST_CASE("Destroying a context shuts it down", "[exec][context]")
{
  auto ctx = std::make_unique<context>(1);
  auto released = std::atomic<bool>{false};
  spawn_until_stopped(*ctx, released);
  ctx = nullptr;
  CHECK(released);
}
