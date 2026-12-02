///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The implementation of arude::exec::strand: its queue, its slots, and the
/// guard that keeps a scheduler completing inline from nesting them.
///

#include "arude/exec/strand.hpp"
#include "arude/exception.hpp"

#include <cstddef>
#include <cstdio>
#include <exception>
#include <mutex>
#include <print>
#include <source_location>
#include <string_view>
#include <utility>

namespace arude::exec
{

namespace
{

///
/// What a slot waits on while it hands a task to its scheduler: whether the
/// scheduler completed the task before its start() returned.
///
struct handoff final
{
  detail::strand_task* expected = nullptr;                          ///< The task handed over.
  detail::strand_completion how = detail::strand_completion::value; ///< How it ended, once arrived is set.
  bool arrived = false; ///< Set where the task completed inside the hand-off.
};

// The hand-off under way on this thread, if any. A scheduler may complete
// what it is given inline, from its start(): an inline scheduler always does,
// and a thread pool being destroyed completes new work stopped on the thread
// that queued it. Were the slot to go on from inside that completion, every
// hand-off would nest one frame deeper, and a long queue would run off the
// end of the stack. Instead the completion is recorded here, and the slot
// goes on once start() has returned. Only the scheduler's own start() runs
// inside a hand-off, never the work, so nothing can wait on a completion
// recorded here.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): per thread, pointing at a frame.
thread_local handoff* current_handoff = nullptr;

///
/// A slot running on a thread, linked to the one it runs inside of, if any:
/// work in one strand's slot can run another's inline.
///
struct slot_frame final
{
  const strand* owner = nullptr;     ///< The strand whose slot this is.
  const slot_frame* outer = nullptr; ///< The slot this one runs inside of.
};

// The innermost slot this thread is running, if any, so that a strand
// destroyed from its own work is caught rather than waited on for ever.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): as above.
thread_local const slot_frame* current_slot = nullptr;

///
/// Whether the calling thread is inside one of a strand's slots.
/// \param owner The strand.
/// \return True where it is.
///
auto in_slot_of(const strand& owner) noexcept -> bool
{
  for(const auto* frame = current_slot; frame != nullptr; frame = frame->outer)
  {
    if(frame->owner == &owner)
    {
      return true;
    }
  }
  return false;
}

///
/// Hands a task to its scheduler.
/// \param task The task.
/// \return Whether, and how, the task completed before the scheduler returned.
///
auto launch(detail::strand_task& task) noexcept -> handoff
{
  auto record = handoff{.expected = &task};
  auto* const previous = std::exchange(current_handoff, &record);
  task.launch(task);
  current_handoff = previous;
  return record;
}

///
/// Checks the limit a strand is given.
/// \param limit The limit.
/// \param location The call site to report.
/// \return The limit, unchanged.
/// \throws arude::exception If the limit is 0.
///
auto checked_limit(const std::size_t limit, const std::source_location location) -> std::size_t
{
  if(limit == 0)
  {
    throw exception<void>{"arude: strand: a strand needs a limit of at least 1.", location};
  }
  return limit;
}

///
/// Reports a strand destroyed in a state it cannot be waited out of, and ends
/// the process.
/// \param reason What was wrong.
///
[[noreturn]] auto abandoned_strand(const std::string_view reason) noexcept -> void
{
  // Straight to stderr, as for an unjoined scope_owner: the log's back end is
  // asynchronous and would not get the chance to write it.
  try
  {
    std::println(stderr, "arude: exec::strand: destroyed {}. Terminating.", reason);
  }
  catch(...) // NOLINT(bugprone-empty-catch): terminating regardless.
  {
  }
  std::terminate();
}

} // namespace

namespace detail
{

///
///
auto strand_access::enqueue(strand& owner, strand_task& task) noexcept -> void
{
  owner.enqueue(task);
}

///
///
auto strand_access::arrived(strand& owner, strand_task& task, const strand_completion how) noexcept -> void
{
  owner.arrived(task, how);
}

} // namespace detail

///
///
strand::strand(const std::size_t limit, const std::source_location location)
  : limit_{checked_limit(limit, location)}
{
}

///
///
strand::~strand() noexcept
{
  if(in_slot_of(*this))
  {
    abandoned_strand("from work running on it, which it would wait for");
  }
  auto lock = std::unique_lock{mutex_};
  if(head_ != nullptr)
  {
    abandoned_strand("with work still waiting in its queue");
  }
  destroying_ = true;
  idle_.wait(lock, [this]() noexcept -> bool { return running_ == 0; });
}

///
///
auto strand::limit() const -> std::size_t
{
  return limit_;
}

///
///
auto strand::enqueue(detail::strand_task& task) noexcept -> void
{
  {
    const auto lock = std::scoped_lock{mutex_};
    if(running_ >= limit_)
    {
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
      return;
    }
    // A free slot means an empty queue: a slot is only given up once it finds
    // the queue empty, so the task cannot overtake one already waiting.
    ++running_;
  }
  if(const auto record = launch(task); record.arrived)
  {
    run(task, record.how);
  }
}

///
///
auto strand::arrived(detail::strand_task& task, const detail::strand_completion how) noexcept -> void
{
  if(current_handoff != nullptr && current_handoff->expected == &task)
  {
    current_handoff->how = how;
    current_handoff->arrived = true;
    return;
  }
  run(task, how);
}

///
///
auto strand::run(detail::strand_task& task, detail::strand_completion how) noexcept -> void
{
  const auto frame = slot_frame{.owner = this, .outer = current_slot};
  current_slot = &frame;
  auto* current = &task;
  auto batch = std::size_t{1};
  while(true)
  {
    if(how != detail::strand_completion::completed)
    {
      current->finish(*current, how == detail::strand_completion::stopped);
    }
    current = take_next();
    if(current == nullptr)
    {
      break;
    }
    if(batch < max_batch)
    {
      ++batch;
      how = detail::strand_completion::value;
      continue;
    }
    // The batch is spent: hand the next task to its scheduler, and go on here
    // only if the scheduler completed it inline.
    batch = 1;
    const auto record = launch(*current);
    if(!record.arrived)
    {
      break;
    }
    how = record.how;
  }
  current_slot = frame.outer;
}

///
///
auto strand::take_next() noexcept -> detail::strand_task*
{
  const auto lock = std::scoped_lock{mutex_};
  auto* const task = head_;
  if(task == nullptr)
  {
    --running_;
    // Under the lock, so that the dtor cannot return, and the strand go,
    // before this is done with it.
    if(destroying_ && running_ == 0)
    {
      idle_.notify_all();
    }
    return nullptr;
  }
  head_ = task->next;
  if(head_ == nullptr)
  {
    tail_ = nullptr;
  }
  return task;
}

} // namespace arude::exec
