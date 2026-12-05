///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::exec::scope_owner: queueing callables and senders into its own scope
/// or a given one, on the process-wide context or an injected one, and the
/// join a deriving class's dtor makes before its members go.
///

#include "arude/exception.hpp"
#include "arude/exec/context.hpp"
#include "arude/exec/exec.hpp"
#include "arude/exec/joining_scope.hpp"
#include "arude/exec/priority.hpp"
#include "arude/exec/scheduler_source.hpp"
#include "arude/exec/scope_owner.hpp"
#include "arude/exec/strand_source.hpp"
#include "arude/exec/thread_pool.hpp"
#include "arude/pimpl_owner.hpp"
#include "test/helpers/exec_shutdown_guard.hpp"

#include <catch2/catch_test_macros.hpp>
#include <stdexec/execution.hpp>

#include <atomic>
#include <cstddef>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace
{

using arude::exec::context;
using arude::exec::priority;
using arude::exec::source_ref;

static_assert(arude::exec::scheduler_source_c<arude::exec::thread_pool>);
static_assert(arude::exec::scheduler_source_c<context>);
static_assert(arude::exec::scheduler_source_c<arude::exec::global_source>);
static_assert(arude::exec::scheduler_source_c<source_ref<context>>);
static_assert(!arude::exec::scheduler_source_c<int>);
static_assert(arude::exec::scheduler_source_c<arude::exec::strand_source<>>);
static_assert(arude::exec::scheduler_source_c<arude::exec::strand_source<source_ref<context>>>);

///
/// Waits until a flag is raised, for work that runs elsewhere.
///
auto wait_for(const std::atomic<bool>& flag) -> void
{
  while(!flag)
  {
    std::this_thread::yield();
  }
}

///
/// A class whose queued work keeps using a member until its stop is
/// requested, so the join in its dtor is the only thing between that work and
/// a destroyed member.
///
class recorder final : private arude::exec::scope_owner<recorder, source_ref<context>>
{
public:
  ///
  /// Ctor.
  /// \param ctx The context to queue on.
  /// \param finished Raised by the dtor if the work had finished by the time
  ///        the join returned.
  ///
  recorder(context& ctx, std::atomic<bool>& finished);

  recorder(const recorder&) = delete;
  recorder(recorder&&) = delete;
  auto operator=(const recorder&) -> recorder& = delete;
  auto operator=(recorder&&) -> recorder& = delete;

  ///
  /// Joins the queued work before anything else goes.
  ///
  ~recorder();

  ///
  /// Queues work that appends to values_ until the stop is requested.
  ///
  auto start_recording() -> void;

private:
  std::atomic<bool>* finished_;
  std::vector<int> values_;
  std::atomic<bool> started_ = false;
  std::atomic<bool> work_done_ = false;
};

///
///
recorder::recorder(context& ctx, std::atomic<bool>& finished)
  : scope_owner{source_ref{ctx}}
  , finished_{&finished}
{
}

///
///
recorder::~recorder()
{
  join_queued_work();
  *finished_ = work_done_.load();
}

///
///
auto recorder::start_recording() -> void
{
  queue(
    stdexec::read_env(stdexec::get_stop_token) | stdexec::then(
                                                   [this](const auto token) noexcept -> void
                                                   {
                                                     started_ = true;
                                                     while(!token.stop_requested())
                                                     {
                                                       values_.push_back(1);
                                                       std::this_thread::yield();
                                                     }
                                                     work_done_ = true;
                                                   }));
  wait_for(started_);
}

///
/// A class that queues whatever it is told to, on the process-wide context.
///
class forwarder final : private arude::exec::scope_owner<forwarder>
{
public:
  forwarder() = default;
  forwarder(const forwarder&) = delete;
  forwarder(forwarder&&) = delete;
  auto operator=(const forwarder&) -> forwarder& = delete;
  auto operator=(forwarder&&) -> forwarder& = delete;

  ///
  /// Joins the queued work.
  ///
  ~forwarder();

  using scope_owner::join_queued_work;
  using scope_owner::queue;
  using scope_owner::scope;
};

///
///
forwarder::~forwarder()
{
  join_queued_work();
}

///
/// A class keeping its state behind a pimpl and queueing work that uses it.
///
// NOLINTNEXTLINE(fuchsia-multiple-inheritance): the storage and the scope are separate concerns, each a base by design.
class hidden final
  : private arude::pimpl_owner<hidden>
  , private arude::exec::scope_owner<hidden, source_ref<context>>
{
public:
  class impl_t; // Defined below; the test needs no second translation unit.

  ///
  /// Ctor.
  /// \param ctx The context to queue on.
  ///
  explicit hidden(context& ctx);
  ~hidden();
  hidden(const hidden&) = delete;
  hidden(hidden&&) = delete;
  auto operator=(const hidden&) -> hidden& = delete;
  auto operator=(hidden&&) -> hidden& = delete;

  ///
  /// Queues an increment of the implementation's counter, and waits for it.
  ///
  auto bump() -> void;

  ///
  /// The counter.
  /// \return Its value.
  ///
  [[nodiscard]] auto count() const -> int;
};

///
/// The implementation, with the state the queued work touches.
///
class hidden::impl_t final
{
public:
  std::atomic<int> counter = 0;
};

///
///
hidden::hidden(context& ctx)
  : pimpl_owner{std::make_unique<impl_t>()}
  , scope_owner{source_ref{ctx}}
{
}

///
///
hidden::~hidden()
{
  join_queued_work();
}

///
///
auto hidden::bump() -> void
{
  auto done = std::atomic<bool>{false};
  queue(
    [this, &done]() -> void
    {
      ++impl().counter;
      done = true;
    },
    priority::low);
  wait_for(done);
}

///
///
auto hidden::count() const -> int
{
  return impl().counter;
}

///
/// A class whose ctor throws once its scope_owner base is built, before it has
/// queued anything.
///
class failing final : private arude::exec::scope_owner<failing, source_ref<context>>
{
public:
  ///
  /// Ctor, which always throws.
  /// \param ctx The context the base would queue on.
  /// \throws std::runtime_error Always.
  ///
  explicit failing(context& ctx);
  ~failing();
  failing(const failing&) = delete;
  failing(failing&&) = delete;
  auto operator=(const failing&) -> failing& = delete;
  auto operator=(failing&&) -> failing& = delete;
};

///
///
failing::failing(context& ctx)
  : scope_owner{source_ref{ctx}}
{
  throw std::runtime_error{"failing to construct on purpose"};
}

///
///
failing::~failing()
{
  join_queued_work();
}

///
/// A callable that can only be moved.
///
class move_only_call final
{
public:
  move_only_call() = default;
  ~move_only_call() = default;
  move_only_call(const move_only_call&) = delete;
  move_only_call(move_only_call&&) = default;
  auto operator=(const move_only_call&) -> move_only_call& = delete;
  auto operator=(move_only_call&&) -> move_only_call& = default;

  ///
  /// Does nothing.
  ///
  auto operator()() const noexcept -> void {}
};

// Refused at queue() as an lvalue, which would have to be copied; accepted as
// an rvalue, which is moved.
template<typename T>
concept forwarder_queues_c = requires(forwarder& owner, T&& work) { owner.queue(std::forward<T>(work)); };

static_assert(!forwarder_queues_c<move_only_call&>);
static_assert(forwarder_queues_c<move_only_call>);

///
/// A class whose queued work runs within a strand of its own, and which
/// records how much of it ran at once.
///
class tally final : private arude::exec::scope_owner<tally, arude::exec::strand_source<source_ref<context>>>
{
public:
  ///
  /// Ctor.
  /// \param ctx The context to queue on.
  /// \param limit How much of the work may run at once.
  ///
  tally(context& ctx, std::size_t limit);

  tally(const tally&) = delete;
  tally(tally&&) = delete;
  auto operator=(const tally&) -> tally& = delete;
  auto operator=(tally&&) -> tally& = delete;

  ///
  /// Joins the queued work.
  ///
  ~tally();

  ///
  /// Queues work, alternating between the priorities.
  /// \param count How many pieces.
  /// \param record_order Whether each piece appends its index to order(),
  ///        which only a limit of 1 makes safe.
  ///
  auto queue_work(int count, bool record_order) -> void;

  ///
  /// The most pieces that ever ran at once.
  /// \return The high-water mark.
  ///
  [[nodiscard]] auto peak() const -> std::size_t;

  ///
  /// The indices recorded, in the order the work ran.
  /// \return The indices.
  ///
  [[nodiscard]] auto order() const -> const std::vector<int>&;

  ///
  /// Waits until every piece queued so far has run, since the join would stop
  /// those that have not.
  /// \param count How many pieces were queued.
  ///
  auto wait_for_work(int count) const -> void;

  using scope_owner::join_queued_work;

private:
  std::atomic<int> done_ = 0;
  std::atomic<std::size_t> running_ = 0;
  std::atomic<std::size_t> peak_ = 0;
  std::vector<int> order_; // Touched by one piece at a time, which is the point.
};

///
///
tally::tally(context& ctx, const std::size_t limit)
  : scope_owner{std::in_place, source_ref{ctx}, limit}
{
}

///
///
tally::~tally()
{
  join_queued_work();
}

///
///
auto tally::queue_work(const int count, const bool record_order) -> void
{
  for(auto index = 0; index < count; ++index)
  {
    queue(
      [this, index, record_order]() noexcept -> void
      {
        const auto now = running_.fetch_add(1) + 1;
        auto seen = peak_.load();
        while(seen < now && !peak_.compare_exchange_weak(seen, now))
        {
          // A failed exchange reloads seen, so the condition is retested against the latest peak.
        }
        if(record_order)
        {
          order_.push_back(index);
        }
        std::this_thread::yield();
        running_.fetch_sub(1);
        ++done_;
      },
      index % 2 == 0 ? priority::normal : priority::low);
  }
}

///
///
auto tally::peak() const -> std::size_t
{
  return peak_.load();
}

///
///
auto tally::order() const -> const std::vector<int>&
{
  return order_;
}

///
///
auto tally::wait_for_work(const int count) const -> void
{
  while(done_ < count)
  {
    std::this_thread::yield();
  }
}

///
/// A class whose queued work runs serialised on the process-wide context.
///
class serial_forwarder final : private arude::exec::scope_owner<serial_forwarder, arude::exec::strand_source<>>
{
public:
  serial_forwarder() = default;
  serial_forwarder(const serial_forwarder&) = delete;
  serial_forwarder(serial_forwarder&&) = delete;
  auto operator=(const serial_forwarder&) -> serial_forwarder& = delete;
  auto operator=(serial_forwarder&&) -> serial_forwarder& = delete;

  ///
  /// Joins the queued work.
  ///
  ~serial_forwarder();

  using scope_owner::join_queued_work;
  using scope_owner::queue;
  using scope_owner::source;
};

///
///
serial_forwarder::~serial_forwarder()
{
  join_queued_work();
}

} // namespace

TEST_CASE("A scope owner's queued work is joined before its members go", "[exec][scope_owner]")
{
  auto ctx = context{2};
  auto finished = std::atomic<bool>{false};
  {
    auto owner = recorder{ctx, finished};
    owner.start_recording();
  }
  CHECK(finished);
}

TEST_CASE("A scope owner queues callables and senders on the global context", "[exec][scope_owner]")
{
  const auto guard = test_helpers::exec_shutdown_guard{};
  arude::exec::start(2);
  {
    auto owner = forwarder{};
    auto called = std::atomic<bool>{false};
    auto sent = std::atomic<bool>{false};

    owner.queue(
      [&called]() -> int
      {
        called = true;
        return 1;
      });
    owner.queue(
      stdexec::just(42) | stdexec::then([&sent](const int value) noexcept -> void { sent = value == 42; }),
      priority::low);
    wait_for(called);
    wait_for(sent);
  }
}

TEST_CASE("A scope owner queues into a scope it is given", "[exec][scope_owner]")
{
  const auto guard = test_helpers::exec_shutdown_guard{};
  arude::exec::start(1);
  {
    auto owner = forwarder{};
    auto ran = std::atomic<bool>{false};
    {
      auto custom = arude::exec::joining_scope{};
      owner.queue(custom, [&ran]() noexcept -> void { ran = true; });
      custom.join();
    }
    CHECK(ran);

    // Its own scope is untouched by the other one's join.
    auto again = std::atomic<bool>{false};
    owner.queue([&again]() noexcept -> void { again = true; });
    wait_for(again);
  }
}

TEST_CASE("Work a scope owner queued may throw without harm", "[exec][scope_owner]")
{
  const auto guard = test_helpers::exec_shutdown_guard{};
  arude::exec::start(1);
  {
    auto owner = forwarder{};
    owner.queue([]() -> void { throw std::runtime_error{"queued work failed on purpose"}; });

    auto after = std::atomic<bool>{false};
    owner.queue([&after]() noexcept -> void { after = true; });
    wait_for(after);
  }
}

TEST_CASE("A sender a scope owner queued may fail with an error that is not an exception", "[exec][scope_owner]")
{
  const auto guard = test_helpers::exec_shutdown_guard{};
  arude::exec::start(1);
  {
    auto owner = forwarder{};
    owner.queue(stdexec::just_error(42));

    auto after = std::atomic<bool>{false};
    owner.queue([&after]() noexcept -> void { after = true; });
    wait_for(after);
  }
}

TEST_CASE("A scope owner refuses to queue while the global context is down", "[exec][scope_owner]")
{
  REQUIRE_FALSE(arude::exec::is_running());
  auto owner = forwarder{};
  try
  {
    owner.queue([]() noexcept -> void {});
    FAIL("queue() did not throw");
  }
  catch(const arude::exception_base& error)
  {
    // The report names this file, not the header queue() is defined in.
    CHECK(std::string_view{error.where().file_name()}.ends_with("test_scope_owner.cpp"));
  }
}

TEST_CASE("A scope owner works beside a pimpl owner", "[exec][scope_owner]")
{
  auto ctx = context{1};
  auto owner = hidden{ctx};
  owner.bump();
  owner.bump();
  CHECK(owner.count() == 2);
}

TEST_CASE("A scope owner whose deriving ctor throws lets the exception through", "[exec][scope_owner]")
{
  auto ctx = context{1};
  REQUIRE_THROWS_AS(failing{ctx}, std::runtime_error);
}

TEST_CASE("A scope owner with a strand source runs its work serialised, in order", "[exec][scope_owner][strand]")
{
  static constexpr auto task_count = 300;

  auto ctx = context{4};
  auto owner = tally{ctx, 1};
  owner.queue_work(task_count, true);
  owner.wait_for_work(task_count);
  owner.join_queued_work();

  auto expected = std::vector<int>(task_count);
  std::ranges::iota(expected, 0);
  CHECK(owner.peak() == 1);
  CHECK(owner.order() == expected);
}

TEST_CASE("A scope owner with a strand source keeps to its limit", "[exec][scope_owner][strand]")
{
  auto ctx = context{4};
  auto owner = tally{ctx, 2};
  owner.queue_work(300, false);
  owner.wait_for_work(300);
  owner.join_queued_work();
  CHECK(owner.peak() <= 2);
}

TEST_CASE("A strand source on the global context defaults to a strand of one", "[exec][scope_owner][strand]")
{
  const auto guard = test_helpers::exec_shutdown_guard{};
  arude::exec::start(2);
  {
    auto owner = serial_forwarder{};
    CHECK(owner.source().limit() == 1);

    auto ran = std::atomic<bool>{false};
    owner.queue([&ran]() noexcept -> void { ran = true; }, priority::low);
    wait_for(ran);
  }
  arude::exec::shutdown();
}
