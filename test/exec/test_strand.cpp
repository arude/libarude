///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::exec::strand: its limit, the order it starts work in, stopping,
/// a scheduler underneath that completes inline, and the teardown of the pool
/// beneath it.
///

#include "arude/exception.hpp"
#include "arude/exec/priority.hpp"
#include "arude/exec/strand.hpp"
#include "arude/exec/thread_pool.hpp"

#include <catch2/catch_test_macros.hpp>
#include <stdexec/execution.hpp>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numeric>
#include <thread>
#include <tuple>
#include <vector>

namespace
{

using arude::exec::priority;
using arude::exec::strand;
using arude::exec::thread_pool;

static_assert(stdexec::scheduler<arude::exec::strand_scheduler<arude::exec::pool_scheduler>>);
static_assert(stdexec::scheduler<arude::exec::strand_scheduler<stdexec::inline_scheduler>>);

///
/// Counts the work running at once, and remembers the most there ever was.
///
class occupancy final
{
public:
  ///
  /// Marks one more running.
  ///
  auto enter() -> void;

  ///
  /// Marks one fewer running.
  ///
  auto leave() -> void;

  ///
  /// How many are running now.
  /// \return The count.
  ///
  [[nodiscard]] auto current() const -> std::size_t;

  ///
  /// The most that ever ran at once.
  /// \return The high-water mark.
  ///
  [[nodiscard]] auto peak() const -> std::size_t;

private:
  std::atomic<std::size_t> current_ = 0;
  std::atomic<std::size_t> peak_ = 0;
};

///
///
auto occupancy::enter() -> void
{
  const auto now = current_.fetch_add(1) + 1;
  auto seen = peak_.load();
  while(seen < now && !peak_.compare_exchange_weak(seen, now))
  {
    // A failed exchange reloads seen, so the condition is retested against the latest peak.
  }
}

///
///
auto occupancy::leave() -> void
{
  current_.fetch_sub(1);
}

///
///
auto occupancy::current() const -> std::size_t
{
  return current_.load();
}

///
///
auto occupancy::peak() const -> std::size_t
{
  return peak_.load();
}

///
/// Waits until a condition holds, or gives up after a few seconds.
/// \param condition What to wait for.
/// \return Whether it came to hold.
///
auto wait_until(auto condition) -> bool
{
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
  while(!condition())
  {
    if(std::chrono::steady_clock::now() > deadline)
    {
      return false;
    }
    std::this_thread::yield();
  }
  return true;
}

///
/// Spawns work on a scheduler that enters, waits for a flag, and leaves.
/// \param scheduler Where it runs.
/// \param scope The scope it is spawned into.
/// \param count How much of it is spawned.
/// \param running Counts it while it runs.
/// \param release What it waits for.
///
auto spawn_held(
  stdexec::scheduler auto scheduler,
  stdexec::counting_scope& scope,
  const std::size_t count,
  occupancy& running,
  const std::atomic<bool>& release) -> void
{
  for(auto index = std::size_t{0}; index < count; ++index)
  {
    stdexec::spawn(
      stdexec::schedule(scheduler) | stdexec::then(
                                       [&running, &release]() noexcept -> void
                                       {
                                         running.enter();
                                         release.wait(false);
                                         running.leave();
                                       }),
      scope.get_token());
  }
}

} // namespace

TEST_CASE("A strand without a limit is refused", "[exec][strand]")
{
  REQUIRE_THROWS_AS(strand{0}, arude::exception_base);
}

TEST_CASE("A strand's schedulers compare by strand and scheduler", "[exec][strand]")
{
  auto pool = thread_pool{1};
  auto first = strand{};
  auto second = strand{};

  CHECK(first.limit() == 1);
  CHECK(first.scheduler(pool.scheduler()) == first.scheduler(pool.scheduler()));
  CHECK(first.scheduler(pool.scheduler()) != first.scheduler(pool.scheduler(priority::low)));
  CHECK(first.scheduler(pool.scheduler()) != second.scheduler(pool.scheduler()));
  CHECK(first.scheduler(pool.scheduler(priority::low)).underlying() == pool.scheduler(priority::low));
}

TEST_CASE("A strand runs work on the scheduler underneath", "[exec][strand]")
{
  auto pool = thread_pool{2};
  auto serial = strand{};

  auto work = stdexec::schedule(serial.scheduler(pool.scheduler())) |
              stdexec::then([&pool]() noexcept -> bool { return pool.is_worker_thread(); });
  const auto result = stdexec::sync_wait(work);
  REQUIRE(result.has_value());
  // NOLINTNEXTLINE(bugprone-unchecked-optional-access): the REQUIRE above checks it.
  CHECK(std::get<0>(*result));
}

TEST_CASE("A strand runs no more than its limit at once", "[exec][strand]")
{
  for(const auto limit : {std::size_t{1}, std::size_t{2}, std::size_t{4}})
  {
    // One thread more than the limit, so that a strand letting one too many
    // through would find a thread to run it on.
    auto pool = thread_pool{limit + 1};
    auto limited = strand{limit};
    auto scope = stdexec::counting_scope{};
    auto running = occupancy{};
    auto release = std::atomic<bool>{false};

    spawn_held(limited.scheduler(pool.scheduler()), scope, limit * 3, running, release);

    REQUIRE(wait_until([&running, limit]() -> bool { return running.current() == limit; }));
    std::this_thread::sleep_for(std::chrono::milliseconds{50});
    CHECK(running.current() == limit);

    release = true;
    release.notify_all();
    std::ignore = stdexec::sync_wait(scope.join());
    CHECK(running.peak() == limit);
  }
}

TEST_CASE("One limit covers every scheduler a strand wraps", "[exec][strand]")
{
  static constexpr auto task_count = 200;

  auto pool = thread_pool{4};
  auto serial = strand{};
  auto scope = stdexec::counting_scope{};
  auto running = occupancy{};
  auto completed = std::atomic<int>{0};

  for(auto index = 0; index < task_count; ++index)
  {
    const auto prio = index % 2 == 0 ? priority::normal : priority::low;
    stdexec::spawn(
      stdexec::schedule(serial.scheduler(pool.scheduler(prio))) | stdexec::then(
                                                                    [&running, &completed]() noexcept -> void
                                                                    {
                                                                      running.enter();
                                                                      std::this_thread::yield();
                                                                      running.leave();
                                                                      ++completed;
                                                                    }),
      scope.get_token());
  }

  std::ignore = stdexec::sync_wait(scope.join());
  CHECK(completed == task_count);
  CHECK(running.peak() == 1);
}

TEST_CASE("A strand starts work in the order it was started", "[exec][strand]")
{
  static constexpr auto task_count = 500;

  auto pool = thread_pool{4};
  auto serial = strand{};
  auto scope = stdexec::counting_scope{};

  // Only ever touched by one task at a time, which is what is under test;
  // ThreadSanitizer reports it otherwise.
  auto order = std::vector<int>{};
  for(auto index = 0; index < task_count; ++index)
  {
    stdexec::spawn(
      stdexec::schedule(serial.scheduler(pool.scheduler())) |
        stdexec::then([&order, index]() noexcept -> void { order.push_back(index); }),
      scope.get_token());
  }

  std::ignore = stdexec::sync_wait(scope.join());
  auto expected = std::vector<int>(task_count);
  std::ranges::iota(expected, 0);
  CHECK(order == expected);
}

TEST_CASE("Work whose stop was requested while it waited completes stopped", "[exec][strand]")
{
  auto pool = thread_pool{2};
  auto serial = strand{};
  auto gate_scope = stdexec::counting_scope{};
  auto scope = stdexec::counting_scope{};
  auto running = occupancy{};
  auto release = std::atomic<bool>{false};
  auto ran = std::atomic<bool>{false};
  auto stopped = std::atomic<bool>{false};

  spawn_held(serial.scheduler(pool.scheduler()), gate_scope, 1, running, release);
  REQUIRE(wait_until([&running]() -> bool { return running.current() == 1; }));

  stdexec::spawn(
    stdexec::schedule(serial.scheduler(pool.scheduler())) |
      stdexec::then([&ran]() noexcept -> void { ran = true; }) |
      stdexec::upon_stopped([&stopped]() noexcept -> void { stopped = true; }),
    scope.get_token());
  scope.request_stop();

  release = true;
  release.notify_all();
  std::ignore = stdexec::sync_wait(scope.join());
  std::ignore = stdexec::sync_wait(gate_scope.join());
  CHECK_FALSE(ran);
  CHECK(stopped);
}

TEST_CASE("A scheduler that completes inline does not nest a strand's slots", "[exec][strand]")
{
  static constexpr auto task_count = 100'000;

  // Far more than one slot's frames take, and far less than a frame per
  // hand-off would, which is some 6000 of them here.
  static constexpr auto stack_bound = std::uintptr_t{64} * 1024;

  auto serial = strand{};
  auto scheduler = serial.scheduler(stdexec::inline_scheduler{});
  auto scope = stdexec::counting_scope{};
  auto completed = 0;
  auto lowest = UINTPTR_MAX;
  auto highest = std::uintptr_t{0};

  auto record = [&completed, &lowest, &highest]() noexcept -> void
  {
    auto marker = 0;
    const auto address = std::bit_cast<std::uintptr_t>(&marker);
    lowest = std::min(lowest, address);
    highest = std::max(highest, address);
    ++completed;
  };

  // The first task queues the rest while it holds the strand's only slot, so
  // they are all waiting when it finishes, and the slot then works through
  // them, handing one to the inline scheduler every max_batch tasks.
  stdexec::spawn(
    stdexec::schedule(scheduler) |
      stdexec::then(
        [&scheduler, &scope, &record]() noexcept -> void
        {
          for(auto index = 1; index < task_count; ++index)
          {
            stdexec::spawn(stdexec::schedule(scheduler) | stdexec::then(record), scope.get_token());
          }
        }),
    scope.get_token());

  std::ignore = stdexec::sync_wait(scope.join());
  CHECK(completed == task_count - 1);
  CHECK(highest - lowest < stack_bound);
}

TEST_CASE("Destroying the pool beneath a strand completes what the strand holds", "[exec][strand]")
{
  static constexpr auto task_count = 1000;

  auto serial = strand{};
  auto pool = std::make_unique<thread_pool>(1);
  auto gate_scope = stdexec::counting_scope{};
  auto scope = stdexec::counting_scope{};
  auto running = occupancy{};
  auto release = std::atomic<bool>{false};
  auto completed = std::atomic<int>{0};

  spawn_held(serial.scheduler(pool->scheduler()), gate_scope, 1, running, release);
  REQUIRE(wait_until([&running]() -> bool { return running.current() == 1; }));

  for(auto index = 0; index < task_count; ++index)
  {
    stdexec::spawn(
      stdexec::schedule(serial.scheduler(pool->scheduler())) |
        stdexec::then([&completed]() noexcept -> void { ++completed; }) |
        stdexec::upon_stopped([&completed]() noexcept -> void { ++completed; }),
      scope.get_token());
  }

  // The worker is held while the dtor begins. Once let go, the strand's slot
  // hands what it holds back to the pool every max_batch tasks, and the pool,
  // going away, completes each stopped on the thread handing it over.
  auto destroyer = std::jthread{[&pool]() noexcept -> void { pool = nullptr; }};
  std::this_thread::sleep_for(std::chrono::milliseconds{20});
  release = true;
  release.notify_all();
  destroyer.join();

  std::ignore = stdexec::sync_wait(scope.join());
  std::ignore = stdexec::sync_wait(gate_scope.join());
  CHECK(completed == task_count);
}
