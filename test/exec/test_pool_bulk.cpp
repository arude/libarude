///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::exec::pool_domain: stdexec::bulk, bulk_chunked and bulk_unchunked
/// after a pool's scheduler, how they are split, what they complete with, and
/// how they stop.
///

#include "arude/exec/pool_domain.hpp"
#include "arude/exec/pool_scheduler.hpp"
#include "arude/exec/priority.hpp"
#include "arude/exec/thread_pool.hpp"

#include <catch2/catch_test_macros.hpp>
#include <stdexec/execution.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace
{

using arude::exec::priority;
using arude::exec::thread_pool;

///
/// Lets a number of callers wait for each other, giving up after a while, so
/// that a test of parallelism fails rather than hangs where there is none.
///
class rendezvous final
{
public:
  ///
  /// Ctor.
  /// \param count The number of callers to wait for.
  ///
  explicit rendezvous(std::size_t count);

  ///
  /// Arrives, and waits for the others.
  /// \return True where all arrived in time.
  ///
  auto arrive_and_wait() -> bool;

private:
  std::mutex mutex_;
  std::condition_variable arrived_;
  std::size_t count_;
  std::size_t waiting_ = 0;
};

///
///
rendezvous::rendezvous(const std::size_t count)
  : count_{count}
{
}

///
///
auto rendezvous::arrive_and_wait() -> bool
{
  static constexpr auto patience = std::chrono::seconds{10};

  auto lock = std::unique_lock{mutex_};
  ++waiting_;
  arrived_.notify_all();
  return arrived_.wait_for(lock, patience, [this]() -> bool { return waiting_ >= count_; });
}

///
/// Counts how often each index of a shape was visited.
///
class visits final
{
public:
  ///
  /// Ctor.
  /// \param shape The number of indices.
  ///
  explicit visits(std::size_t shape);

  ///
  /// Counts a visit.
  /// \param index The index visited.
  ///
  auto add(std::size_t index) -> void;

  ///
  /// Whether every index was visited exactly once.
  /// \return True where it was.
  ///
  [[nodiscard]] auto each_once() const -> bool;

private:
  std::vector<std::atomic<int>> counts_;
};

///
///
visits::visits(const std::size_t shape)
  : counts_(shape)
{
}

///
///
auto visits::add(const std::size_t index) -> void
{
  counts_.at(index).fetch_add(1, std::memory_order_relaxed);
}

///
///
auto visits::each_once() const -> bool
{
  return std::ranges::all_of(counts_, [](const std::atomic<int>& count) -> bool { return count.load() == 1; });
}

} // namespace

TEST_CASE("Chunks cover a shape once, as evenly as it goes", "[exec][pool_domain]")
{
  for(const auto shape : {1, 2, 7, 64, 1001})
  {
    for(auto count = std::size_t{1}; std::cmp_less_equal(count, shape) && count <= 9; ++count)
    {
      auto next = 0;
      for(auto index = std::size_t{0}; index < count; ++index)
      {
        const auto [begin, end] = arude::exec::detail::chunk_bounds(shape, index, count);
        CHECK(begin == next);
        CHECK(end - begin >= shape / static_cast<int>(count));
        CHECK(end - begin <= (shape / static_cast<int>(count)) + 1);
        next = end;
      }
      CHECK(next == shape);
    }
  }

  // A shape of a narrow unsigned type does not overflow on the way.
  const auto [begin, end] = arude::exec::detail::chunk_bounds(std::uint8_t{255}, 2, 3);
  CHECK(begin == 170);
  CHECK(end == 255);
}

TEST_CASE("Bulk with a parallel policy runs on several of a pool's threads at once", "[exec][pool_domain]")
{
  static constexpr auto threads = std::size_t{4};

  auto pool = thread_pool{threads};
  auto meeting = rendezvous{threads};
  auto all_met = std::atomic<bool>{true};

  // Every index waits for all the others: only agents running side by side get
  // past, where one agent running them in turn would give up.
  std::ignore = stdexec::sync_wait(
    stdexec::schedule(pool.scheduler()) | stdexec::bulk(
                                            stdexec::par,
                                            threads,
                                            [&](std::size_t) -> void
                                            {
                                              if(!meeting.arrive_and_wait())
                                              {
                                                all_met = false;
                                              }
                                            }));
  CHECK(all_met);
}

TEST_CASE("Each bulk algorithm visits every index exactly once", "[exec][pool_domain]")
{
  static constexpr auto shape = std::size_t{1001};

  auto pool = thread_pool{3};
  auto seen = visits{shape};

  SECTION("bulk")
  {
    std::ignore = stdexec::sync_wait(
      stdexec::schedule(pool.scheduler()) |
      stdexec::bulk(stdexec::par, shape, [&](const std::size_t index) -> void { seen.add(index); }));
  }
  SECTION("bulk_chunked")
  {
    std::ignore = stdexec::sync_wait(
      stdexec::schedule(pool.scheduler()) | stdexec::bulk_chunked(
                                              stdexec::par,
                                              shape,
                                              [&](std::size_t begin, const std::size_t end) -> void
                                              {
                                                for(; begin != end; ++begin)
                                                {
                                                  seen.add(begin);
                                                }
                                              }));
  }
  SECTION("bulk_unchunked")
  {
    std::ignore = stdexec::sync_wait(
      stdexec::schedule(pool.scheduler()) |
      stdexec::bulk_unchunked(stdexec::par, shape, [&](const std::size_t index) -> void { seen.add(index); }));
  }

  CHECK(seen.each_once());
}

TEST_CASE("Bulk passes its predecessor's values to every index and then on", "[exec][pool_domain]")
{
  static constexpr auto shape = 100;

  auto pool = thread_pool{3};
  auto work = stdexec::schedule(pool.scheduler(priority::low)) |
              stdexec::then([]() -> std::vector<int> { return std::vector<int>(shape); }) |
              stdexec::bulk(
                stdexec::par,
                shape,
                [](const int index, std::vector<int>& values) noexcept -> void
                { values.at(static_cast<std::size_t>(index)) = index; });
  auto result = stdexec::sync_wait(work);
  REQUIRE(result.has_value());
  // NOLINTNEXTLINE(bugprone-unchecked-optional-access): the REQUIRE above checks it.
  auto& [values] = *result;

  REQUIRE(values.size() == shape);
  for(auto index = 0; index < shape; ++index)
  {
    CHECK(values.at(static_cast<std::size_t>(index)) == index);
  }
}

TEST_CASE("Bulk with a sequenced policy runs as one chunk on the pool", "[exec][pool_domain]")
{
  auto pool = thread_pool{3};
  auto calls = 0;
  auto on_pool = false;
  auto chunk = std::pair{-1, -1};

  std::ignore = stdexec::sync_wait(
    stdexec::schedule(pool.scheduler()) | stdexec::bulk_chunked(
                                            stdexec::seq,
                                            50,
                                            [&](const int begin, const int end) -> void
                                            {
                                              ++calls;
                                              on_pool = pool.is_worker_thread();
                                              chunk = {begin, end};
                                            }));
  CHECK(calls == 1);
  CHECK(on_pool);
  CHECK(chunk == std::pair{0, 50});
}

TEST_CASE("Bulk over an empty shape sends its values without calling the function", "[exec][pool_domain]")
{
  auto pool = thread_pool{2};
  auto called = std::atomic<bool>{false};

  auto work = stdexec::schedule(pool.scheduler()) |
              stdexec::then([]() noexcept -> int { return 42; }) |
              stdexec::bulk(stdexec::par, 0, [&](int, int) noexcept -> void { called = true; });
  const auto result = stdexec::sync_wait(work);
  REQUIRE(result.has_value());
  // NOLINTNEXTLINE(bugprone-unchecked-optional-access): the REQUIRE above checks it.
  const auto [value] = *result;

  CHECK(value == 42);
  CHECK_FALSE(called);
}

TEST_CASE("Bulk sends the exception its function throws", "[exec][pool_domain]")
{
  auto pool = thread_pool{3};
  auto calls = std::atomic<int>{0};

  auto work = stdexec::schedule(pool.scheduler()) | stdexec::bulk(
                                                      stdexec::par,
                                                      30,
                                                      [&](const int index) -> void
                                                      {
                                                        ++calls;
                                                        if(index == 7)
                                                        {
                                                          throw std::runtime_error{"index 7"};
                                                        }
                                                      });
  CHECK_THROWS_AS(stdexec::sync_wait(work), std::runtime_error);

  // The chunk holding index 7 stops there; the others run to the end before
  // the error is sent.
  CHECK(calls >= 8);
}

TEST_CASE("Bulk whose stop was requested before its chunks ran completes stopped", "[exec][pool_domain]")
{
  auto pool = thread_pool{2};
  auto source = stdexec::inplace_stop_source{};
  auto called = std::atomic<bool>{false};

  // The schedule completes before the stop, so it is bulk's own check that
  // sees it.
  auto work = stdexec::schedule(pool.scheduler()) |
              stdexec::then([&source]() noexcept -> void { source.request_stop(); }) |
              stdexec::bulk(stdexec::par, 8, [&](int) noexcept -> void { called = true; });
  const auto result =
    stdexec::sync_wait(stdexec::write_env(work, stdexec::prop{stdexec::get_stop_token, source.get_token()}));

  CHECK_FALSE(result.has_value());
  CHECK_FALSE(called);
}

TEST_CASE("Destroying a pool completes the bulk chunks it still holds", "[exec][pool_domain]")
{
  auto pool = std::make_unique<thread_pool>(1);
  auto scope = stdexec::counting_scope{};
  auto entered = std::atomic<bool>{false};
  auto open = std::atomic<bool>{false};
  auto called = std::atomic<bool>{false};
  auto stopped = std::atomic<bool>{false};

  // The worker is held before the bulk until the dtor has begun, so the chunk
  // it then queues is completed by the dtor rather than run.
  stdexec::spawn(
    stdexec::schedule(pool->scheduler()) |
      stdexec::then(
        [&]() noexcept -> void
        {
          entered = true;
          entered.notify_all();
          open.wait(false);
        }) |
      stdexec::bulk(stdexec::par, 4, [&](int) noexcept -> void { called = true; }) |
      stdexec::upon_stopped([&stopped]() noexcept -> void { stopped = true; }),
    scope.get_token());
  entered.wait(false);

  auto destroyer = std::jthread{[&pool]() noexcept -> void { pool = nullptr; }};
  std::this_thread::sleep_for(std::chrono::milliseconds{20});
  open = true;
  open.notify_all();
  destroyer.join();

  std::ignore = stdexec::sync_wait(scope.join());
  CHECK_FALSE(called);
  CHECK(stopped);
}

TEST_CASE("Bulk with a function that cannot throw can be spawned", "[exec][pool_domain]")
{
  static constexpr auto shape = std::size_t{64};

  auto pool = thread_pool{2};
  auto scope = stdexec::counting_scope{};
  auto seen = visits{shape};

  // stdexec::spawn refuses a sender that can fail, so this compiling is half
  // the test: running on the pool adds no error completion.
  stdexec::spawn(
    stdexec::schedule(pool.scheduler()) |
      stdexec::bulk(stdexec::par, shape, [&seen](const std::size_t index) noexcept -> void { seen.add(index); }),
    scope.get_token());
  std::ignore = stdexec::sync_wait(scope.join());

  CHECK(seen.each_once());
}

TEST_CASE("Bulk after a sender that does not complete on a pool is left to stdexec", "[exec][pool_domain]")
{
  auto threads = std::set<std::thread::id>{};
  std::ignore = stdexec::sync_wait(
    stdexec::just() |
    stdexec::bulk(stdexec::par, 4, [&threads](int) -> void { threads.insert(std::this_thread::get_id()); }));
  CHECK(threads == std::set{std::this_thread::get_id()});
}
