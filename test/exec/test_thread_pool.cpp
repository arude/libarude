///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::exec::thread_pool and its scheduler: where work runs, in what order
/// the two priorities are taken, stealing, stopping, and teardown.
///

#include "arude/exception.hpp"
#include "arude/exec/pool_scheduler.hpp"
#include "arude/exec/priority.hpp"
#include "arude/exec/thread_pool.hpp"

#include <catch2/catch_test_macros.hpp>
#include <stdexec/execution.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <mutex>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace
{

using arude::exec::priority;
using arude::exec::thread_pool;

///
/// Holds a single-threaded pool's only worker until released, so that the
/// tests can queue work behind it in a known order.
///
class gate final
{
public:
  ///
  /// Queues the blocking task and waits until the worker is inside it.
  /// \param pool The pool to block.
  /// \param scope The scope the task is spawned into.
  ///
  gate(thread_pool& pool, stdexec::counting_scope& scope);

  ///
  /// Lets the worker go on.
  ///
  auto open() -> void;

private:
  std::atomic<bool> entered_ = false;
  std::atomic<bool> open_ = false;
};

///
///
gate::gate(thread_pool& pool, stdexec::counting_scope& scope)
{
  stdexec::spawn(
    stdexec::schedule(pool.scheduler()) | stdexec::then(
                                            [this]() noexcept -> void
                                            {
                                              entered_ = true;
                                              entered_.notify_all();
                                              open_.wait(false);
                                            }),
    scope.get_token());
  entered_.wait(false);
}

///
///
auto gate::open() -> void
{
  open_ = true;
  open_.notify_all();
}

///
/// Records the order tasks ran in.
///
class journal final
{
public:
  ///
  /// Appends an entry.
  /// \param entry What ran.
  ///
  auto add(int entry) -> void;

  ///
  /// The entries so far.
  /// \return A copy of them.
  ///
  [[nodiscard]] auto entries() -> std::vector<int>;

private:
  std::mutex mutex_;
  std::vector<int> entries_;
};

///
///
auto journal::add(const int entry) -> void
{
  const auto lock = std::scoped_lock{mutex_};
  entries_.push_back(entry);
}

///
///
auto journal::entries() -> std::vector<int>
{
  const auto lock = std::scoped_lock{mutex_};
  return entries_;
}

///
/// Spawns a task that records entry into the journal.
///
auto spawn_entry(thread_pool& pool, const priority prio, stdexec::counting_scope& scope, journal& log, const int entry)
  -> void
{
  stdexec::spawn(
    stdexec::schedule(pool.scheduler(prio)) | stdexec::then([&log, entry]() noexcept -> void { log.add(entry); }),
    scope.get_token());
}

} // namespace

TEST_CASE("A pool runs work on its own threads", "[exec][thread_pool]")
{
  auto pool = thread_pool{2};
  REQUIRE(pool.thread_count() == 2);
  CHECK_FALSE(pool.is_worker_thread());

  auto work =
    stdexec::schedule(pool.scheduler()) | stdexec::then([&pool]() noexcept -> bool { return pool.is_worker_thread(); });
  const auto result = stdexec::sync_wait(work);
  REQUIRE(result.has_value());
  // NOLINTNEXTLINE(bugprone-unchecked-optional-access): the REQUIRE above checks it.
  CHECK(std::get<0>(*result));
}

TEST_CASE("A pool without threads is refused", "[exec][thread_pool]")
{
  REQUIRE_THROWS_AS(thread_pool{0}, arude::exception_base);
}

TEST_CASE("A pool's schedulers compare by pool and priority", "[exec][thread_pool]")
{
  auto pool = thread_pool{1};
  auto other = thread_pool{1};

  CHECK(pool.scheduler() == pool.scheduler(priority::normal));
  CHECK(pool.scheduler(priority::low) == pool.scheduler(priority::low));
  CHECK_FALSE(pool.scheduler(priority::low) == pool.scheduler(priority::normal));
  CHECK_FALSE(pool.scheduler() == other.scheduler());
  CHECK(pool.scheduler(priority::low).priority() == priority::low);
  CHECK(stdexec::get_forward_progress_guarantee(pool.scheduler()) == stdexec::forward_progress_guarantee::parallel);
  CHECK(
    stdexec::get_completion_scheduler<stdexec::set_value_t>(
      stdexec::get_env(stdexec::schedule(pool.scheduler(priority::low)))) == pool.scheduler(priority::low));
}

TEST_CASE("A pool runs everything queued on it", "[exec][thread_pool]")
{
  static constexpr auto task_count = 2000;

  auto pool = thread_pool{4};
  auto scope = stdexec::counting_scope{};
  auto done = std::atomic<int>{0};
  for(auto index = 0; index < task_count; ++index)
  {
    const auto prio = index % 3 == 0 ? priority::low : priority::normal;
    stdexec::spawn(
      stdexec::schedule(pool.scheduler(prio)) | stdexec::then([&done]() noexcept -> void { ++done; }),
      scope.get_token());
  }
  std::ignore = stdexec::sync_wait(scope.join());
  CHECK(done == task_count);
}

TEST_CASE("Idle workers steal work queued on another worker", "[exec][thread_pool]")
{
  static constexpr auto worker_count = 4;

  auto pool = thread_pool{worker_count};
  auto scope = stdexec::counting_scope{};
  auto arrived = std::atomic<int>{0};
  auto all_met = std::atomic<int>{0};

  // Every task is queued from inside one worker, so all of them land on that
  // worker's own queue. Each waits until all of them are running at once,
  // which only happens if the other workers take them from that queue.
  auto spawn_all = [&]() noexcept -> void
  {
    for(auto index = 0; index < worker_count; ++index)
    {
      stdexec::spawn(
        stdexec::schedule(pool.scheduler()) |
          stdexec::then(
            [&]() noexcept -> void
            {
              ++arrived;
              const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
              while(arrived < worker_count && std::chrono::steady_clock::now() < deadline)
              {
                std::this_thread::yield();
              }
              if(arrived == worker_count)
              {
                ++all_met;
              }
            }),
        scope.get_token());
    }
  };
  std::ignore = stdexec::sync_wait(stdexec::schedule(pool.scheduler()) | stdexec::then(spawn_all));
  std::ignore = stdexec::sync_wait(scope.join());
  CHECK(all_met == worker_count);
}

TEST_CASE("Normal work is taken ahead of low work", "[exec][thread_pool]")
{
  auto pool = thread_pool{1};
  auto scope = stdexec::counting_scope{};
  auto log = journal{};
  auto blocker = gate{pool, scope};

  spawn_entry(pool, priority::low, scope, log, 0);
  spawn_entry(pool, priority::normal, scope, log, 1);
  spawn_entry(pool, priority::normal, scope, log, 2);
  spawn_entry(pool, priority::normal, scope, log, 3);
  blocker.open();
  std::ignore = stdexec::sync_wait(scope.join());

  CHECK(log.entries() == std::vector{1, 2, 3, 0});
}

TEST_CASE("Low work is not starved by normal work", "[exec][thread_pool]")
{
  static constexpr auto normal_count = static_cast<int>(thread_pool::low_priority_interval) * 3;
  static constexpr auto low_entry = -1;

  auto pool = thread_pool{1};
  auto scope = stdexec::counting_scope{};
  auto log = journal{};
  auto blocker = gate{pool, scope};

  spawn_entry(pool, priority::low, scope, log, low_entry);
  for(auto index = 0; index < normal_count; ++index)
  {
    spawn_entry(pool, priority::normal, scope, log, index);
  }
  blocker.open();
  std::ignore = stdexec::sync_wait(scope.join());

  const auto entries = log.entries();
  REQUIRE(entries.size() == static_cast<std::size_t>(normal_count) + 1);
  // The gate was the worker's first task, and the low one is due as its
  // low_priority_interval-th, after interval - 2 normal ones. Polls that found
  // nothing, before the gate, must not have counted.
  const auto low_at = static_cast<std::size_t>(std::ranges::find(entries, low_entry) - entries.begin());
  CHECK(low_at == thread_pool::low_priority_interval - 2);
}

TEST_CASE("Work whose stop was requested before it ran completes stopped", "[exec][thread_pool]")
{
  auto pool = thread_pool{1};
  auto scope = stdexec::counting_scope{};
  auto gate_scope = stdexec::counting_scope{};
  auto blocker = gate{pool, gate_scope};
  auto ran = std::atomic<bool>{false};
  auto stopped = std::atomic<bool>{false};

  stdexec::spawn(
    stdexec::schedule(pool.scheduler()) |
      stdexec::then([&ran]() noexcept -> void { ran = true; }) |
      stdexec::upon_stopped([&stopped]() noexcept -> void { stopped = true; }),
    scope.get_token());
  scope.request_stop();
  blocker.open();
  std::ignore = stdexec::sync_wait(scope.join());
  std::ignore = stdexec::sync_wait(gate_scope.join());

  CHECK_FALSE(ran);
  CHECK(stopped);
}

TEST_CASE("Destroying a pool completes what it still holds", "[exec][thread_pool]")
{
  static constexpr auto task_count = 8;

  auto pool = std::make_unique<thread_pool>(1);
  auto scope = stdexec::counting_scope{};
  auto gate_scope = stdexec::counting_scope{};
  auto blocker = gate{*pool, gate_scope};
  auto completed = std::atomic<int>{0};

  for(auto index = 0; index < task_count; ++index)
  {
    stdexec::spawn(
      stdexec::schedule(pool->scheduler()) |
        stdexec::then([&completed]() noexcept -> void { ++completed; }) |
        stdexec::upon_stopped([&completed]() noexcept -> void { ++completed; }),
      scope.get_token());
  }

  // The worker is held in the gate while the dtor begins, so most or all of
  // the tasks are still queued when it drains. Whichever way each one goes,
  // every one of them completes exactly once and the scope can be joined.
  auto destroyer = std::jthread{[&pool]() noexcept -> void { pool = nullptr; }};
  std::this_thread::sleep_for(std::chrono::milliseconds{20});
  blocker.open();
  destroyer.join();

  std::ignore = stdexec::sync_wait(scope.join());
  std::ignore = stdexec::sync_wait(gate_scope.join());
  CHECK(completed == task_count);
}
