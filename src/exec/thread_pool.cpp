///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The implementation of arude::exec::thread_pool: its queues, its workers,
/// and how they sleep and wake.
///

#include "arude/exec/thread_pool.hpp"
#include "arude/exception.hpp"
#include "arude/exec/detail/pool_task.hpp"
#include "arude/exec/pool_scheduler.hpp"
#include "arude/exec/priority.hpp"
#include "arude/pimpl_owner.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <memory>
#include <mutex>
#include <source_location>
#include <thread>
#include <vector>

namespace arude::exec
{

namespace
{

// The size a queue is aligned to, so that neighbouring workers' queues, which
// sit side by side in one vector, do not share a cache line and contend on
// every push and pop. Fixed rather than taken from
// std::hardware_destructive_interference_size, which GCC warns may differ
// between the compilations of one program; 64 bytes is right for x86-64 and
// most ARM cores, and only costs a little memory where it is not.
inline constexpr auto queue_alignment = std::size_t{64};

///
/// A first-in, first-out queue of tasks, threaded through the tasks
/// themselves and guarded by a mutex.
///
/// It can be closed, after which it accepts nothing more: what the pool's dtor
/// does to every queue, so that work queued during the teardown is not left
/// behind in a queue nobody will look at again.
///
class alignas(queue_alignment) task_queue final
{
public:
  ///
  /// Appends a task unless the queue is closed.
  /// \param task The task.
  /// \return False if the queue is closed and the task was not taken.
  ///
  [[nodiscard]] auto push(detail::pool_task& task) noexcept -> bool;

  ///
  /// Removes the oldest task.
  /// \return The task, or nullptr where the queue is empty.
  ///
  [[nodiscard]] auto pop() noexcept -> detail::pool_task*;

  ///
  /// Closes the queue and hands back what was left in it.
  /// \return The first of the remaining tasks, linked through their next
  ///         members, or nullptr.
  ///
  [[nodiscard]] auto close() noexcept -> detail::pool_task*;

private:
  std::mutex mutex_;
  detail::pool_task* head_ = nullptr;
  detail::pool_task* tail_ = nullptr;
  bool closed_ = false;

  // Read without the lock, so that a worker looking for work can pass over
  // an empty queue without taking its mutex. Only a hint: pop() decides under
  // the lock.
  std::atomic<std::size_t> size_ = 0;
};

///
///
auto task_queue::push(detail::pool_task& task) noexcept -> bool
{
  const auto lock = std::scoped_lock{mutex_};
  if(closed_)
  {
    return false;
  }
  task.next = nullptr;
  if(tail_ == nullptr)
  {
    head_ = &task;
  }
  else
  {
    tail_->next = &task;
  }
  tail_ = &task;
  size_.fetch_add(1, std::memory_order_relaxed);
  return true;
}

///
///
auto task_queue::pop() noexcept -> detail::pool_task*
{
  if(size_.load(std::memory_order_relaxed) == 0)
  {
    return nullptr;
  }
  const auto lock = std::scoped_lock{mutex_};
  auto* const task = head_;
  if(task != nullptr)
  {
    head_ = task->next;
    if(head_ == nullptr)
    {
      tail_ = nullptr;
    }
    size_.fetch_sub(1, std::memory_order_relaxed);
  }
  return task;
}

///
///
auto task_queue::close() noexcept -> detail::pool_task*
{
  const auto lock = std::scoped_lock{mutex_};
  closed_ = true;
  auto* const tasks = head_;
  head_ = nullptr;
  tail_ = nullptr;
  size_.store(0, std::memory_order_relaxed);
  return tasks;
}

///
/// Checks the thread count a pool is asked for.
/// \param thread_count The count.
/// \param location The call site to report.
/// \return The count, unchanged.
/// \throws arude::exception If the count is 0.
///
auto checked_thread_count(const std::size_t thread_count, const std::source_location location) -> std::size_t
{
  if(thread_count == 0)
  {
    throw exception<void>{"arude: thread_pool: a pool needs at least one thread.", location};
  }
  return thread_count;
}

} // namespace

///
/// Every member of a thread pool, kept out of the header.
///
class thread_pool::impl_t final
{
public:
  ///
  /// Ctor, which starts the threads.
  /// \param owner The pool this implements, which the workers report as theirs.
  /// \param thread_count The number of threads, at least 1.
  /// \throws std::system_error If a thread cannot be started, after stopping
  ///         those that were.
  ///
  impl_t(const thread_pool& owner, std::size_t thread_count);

  ///
  /// Dtor, which stops and joins the threads and completes what is left as
  /// stopped.
  ///
  ~impl_t() noexcept;

  impl_t(const impl_t&) = delete;
  impl_t(impl_t&&) = delete;
  auto operator=(const impl_t&) -> impl_t& = delete;
  auto operator=(impl_t&&) -> impl_t& = delete;

  ///
  /// \see thread_pool::enqueue()
  ///
  auto enqueue(detail::pool_task& task, priority prio) noexcept -> void;

  ///
  /// \see thread_pool::thread_count()
  ///
  [[nodiscard]] auto thread_count() const noexcept -> std::size_t;

  ///
  /// \see thread_pool::is_worker_thread()
  ///
  [[nodiscard]] auto is_worker_thread() const noexcept -> bool;

private:
  ///
  /// What each thread runs until the pool stops.
  /// \param index The thread's own queue.
  ///
  auto work(std::size_t index) noexcept -> void;

  ///
  /// Finds the next task for a worker, in the order the class documents.
  /// \param index The worker's own queue.
  /// \param taken The worker's running count of tasks, advanced here.
  /// \return The task, or nullptr where there is none anywhere.
  ///
  [[nodiscard]] auto next_task(std::size_t index, std::size_t& taken) noexcept -> detail::pool_task*;

  ///
  /// Takes a task off one queue, accounting for it.
  /// \param queue The queue.
  /// \return The task, or nullptr.
  ///
  [[nodiscard]] auto take(task_queue& queue) noexcept -> detail::pool_task*;

  ///
  /// Stops the threads after their current task and joins them.
  ///
  auto stop() noexcept -> void;

  ///
  /// Closes a queue and completes what was in it as stopped.
  /// \param queue The queue.
  ///
  static auto drain(task_queue& queue) noexcept -> void;

  // Ordered for size, not by theme: a task_queue is aligned to a cache line,
  // so it goes first, and the rest packs in behind it. Nothing depends on
  // the order of construction: the threads are started in the ctor's body,
  // once every member exists, and joined in the dtor's, before any goes.
  task_queue low_queue_;
  const thread_pool* owner_;

  // Tasks queued and not yet taken. Raised before a task is pushed and
  // lowered when one is taken, so a worker that sees zero has no task it
  // could find; see enqueue() for how this pairs with sleepers_.
  std::atomic<std::size_t> pending_ = 0;
  std::atomic<std::size_t> sleepers_ = 0;
  std::atomic<std::size_t> next_queue_ = 0;

  // Sized once, and never resized: a task_queue cannot be moved.
  std::vector<task_queue> queues_;
  std::vector<std::thread> threads_;
  std::mutex sleep_mutex_;
  std::condition_variable wake_;
  std::atomic<bool> stopping_ = false;
};

namespace
{

///
/// The pool, and the queue within it, that a thread works for.
///
struct worker_identity final
{
  const thread_pool* pool = nullptr; ///< Null on every thread that is not a worker.
  std::size_t index = 0;             ///< The worker's own queue.
};

///
/// The calling thread's identity, one per thread.
/// \return The identity, which a worker fills in as it starts.
///
auto current_worker() noexcept -> worker_identity&
{
  thread_local auto identity = worker_identity{};
  return identity;
}

} // namespace

///
///
thread_pool::impl_t::impl_t(const thread_pool& owner, const std::size_t thread_count)
  : owner_{&owner}
  , queues_(thread_count)
{
  threads_.reserve(thread_count);
  try
  {
    for(auto index = std::size_t{0}; index < thread_count; ++index)
    {
      threads_.emplace_back([this, index]() -> void { work(index); });
    }
  }
  catch(...)
  {
    stop();
    throw;
  }
}

///
///
thread_pool::impl_t::~impl_t() noexcept
{
  stop();
  for(auto& queue : queues_)
  {
    drain(queue);
  }
  drain(low_queue_);
}

///
///
auto thread_pool::impl_t::enqueue(detail::pool_task& task, const priority prio) noexcept -> void
{
  auto& queue = [&]() -> task_queue&
  {
    if(prio == priority::low)
    {
      return low_queue_;
    }
    if(const auto& worker = current_worker(); worker.pool == owner_)
    {
      return queues_[worker.index];
    }
    return queues_[next_queue_.fetch_add(1, std::memory_order_relaxed) % queues_.size()];
  }();

  // Raised before the push so that a worker deciding whether to sleep cannot
  // miss this task: either it sees pending_ raised, or this reads sleepers_
  // after the worker raised it, and wakes it. Both are sequentially consistent
  // for exactly that. A worker that wakes before the push lands finds nothing,
  // sees pending_ still raised, and looks again.
  pending_.fetch_add(1);
  if(!queue.push(task))
  {
    // The pool is being destroyed and this queue already drained.
    pending_.fetch_sub(1);
    task.execute(task, true);
    return;
  }
  if(sleepers_.load() > 0)
  {
    {
      // Taking the mutex orders this after a worker that is between checking
      // the predicate and waiting, so the notification cannot fall in the
      // gap. Released before notifying, so the worker it wakes does not wake
      // straight into a mutex still held here.
      const auto lock = std::scoped_lock{sleep_mutex_};
    }
    wake_.notify_one();
  }
}

///
///
auto thread_pool::impl_t::thread_count() const noexcept -> std::size_t
{
  return queues_.size();
}

///
///
auto thread_pool::impl_t::is_worker_thread() const noexcept -> bool
{
  return current_worker().pool == owner_;
}

///
///
auto thread_pool::impl_t::work(const std::size_t index) noexcept -> void
{
  current_worker() = worker_identity{.pool = owner_, .index = index};
  auto taken = std::size_t{0};
  while(!stopping_.load(std::memory_order_acquire))
  {
    if(auto* const task = next_task(index, taken))
    {
      task->execute(*task, false);
      continue;
    }

    auto lock = std::unique_lock{sleep_mutex_};
    sleepers_.fetch_add(1);
    wake_.wait(lock, [this]() -> bool { return stopping_.load() || pending_.load() > 0; });
    sleepers_.fetch_sub(1);
  }
  current_worker() = worker_identity{};
}

///
///
auto thread_pool::impl_t::next_task(const std::size_t index, std::size_t& taken) noexcept -> detail::pool_task*
{
  auto* const task = [this, index, taken]() -> detail::pool_task*
  {
    // The next task taken is the one whose turn may go to low work. Only a
    // task actually taken advances the count: a worker that wakes and finds
    // nothing has not taken one.
    if((taken + 1) % low_priority_interval == 0)
    {
      if(auto* const low = take(low_queue_))
      {
        return low;
      }
    }
    if(auto* const own = take(queues_[index]))
    {
      return own;
    }
    for(auto offset = std::size_t{1}; offset < queues_.size(); ++offset)
    {
      if(auto* const stolen = take(queues_[(index + offset) % queues_.size()]))
      {
        return stolen;
      }
    }
    return take(low_queue_);
  }();
  if(task != nullptr)
  {
    ++taken;
  }
  return task;
}

///
///
auto thread_pool::impl_t::take(task_queue& queue) noexcept -> detail::pool_task*
{
  auto* const task = queue.pop();
  if(task != nullptr)
  {
    pending_.fetch_sub(1);
  }
  return task;
}

///
///
auto thread_pool::impl_t::stop() noexcept -> void
{
  {
    // Under the mutex, so that a worker between checking the predicate and
    // waiting cannot miss it.
    const auto lock = std::scoped_lock{sleep_mutex_};
    stopping_.store(true);
  }
  wake_.notify_all();
  for(auto& thread : threads_)
  {
    thread.join();
  }
  threads_.clear();
}

///
///
auto thread_pool::impl_t::drain(task_queue& queue) noexcept -> void
{
  auto* task = queue.close();
  while(task != nullptr)
  {
    // Read before completing: the completion may destroy the task.
    auto* const next = task->next;
    task->execute(*task, true);
    task = next;
  }
}

///
///
thread_pool::thread_pool(const std::size_t thread_count, const std::source_location location)
  : pimpl_owner{std::make_unique<impl_t>(*this, checked_thread_count(thread_count, location))}
{
}

///
///
thread_pool::~thread_pool() noexcept = default;

///
///
auto thread_pool::scheduler(const priority prio) -> pool_scheduler
{
  return pool_scheduler{*this, prio};
}

///
///
auto thread_pool::thread_count() const -> std::size_t
{
  return impl().thread_count();
}

///
///
auto thread_pool::current() -> const thread_pool*
{
  return current_worker().pool;
}

///
///
auto thread_pool::is_worker_thread() const -> bool
{
  return impl().is_worker_thread();
}

///
///
auto thread_pool::enqueue(detail::pool_task& task, const priority prio) noexcept -> void
{
  impl().enqueue(task, prio);
}

///
///
auto detail::pool_access::enqueue(thread_pool& pool, pool_task& task, const priority prio) noexcept -> void
{
  pool.enqueue(task, prio);
}

///
///
auto detail::pool_access::thread_count(const thread_pool& pool) noexcept -> std::size_t
{
  return pool.thread_count();
}

} // namespace arude::exec
