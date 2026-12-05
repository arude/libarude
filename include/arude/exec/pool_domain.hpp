///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::exec::pool_domain, the stdexec domain of an arude::exec::thread_pool,
/// which runs stdexec::bulk, bulk_chunked and bulk_unchunked across the pool's
/// threads, and the sender and operation state that do it.
///
#pragma once

#include "arude/exec/detail/pool_task.hpp"
#include "arude/exec/priority.hpp"

#include <stdexec/execution.hpp>

#include <algorithm>
#include <atomic>
#include <concepts>
#include <cstddef>
#include <exception>
#include <functional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace arude::exec
{

// Only named here, to recognise a sender that completes on a pool, and read
// through a dependent expression; the full type is in
// arude/exec/pool_scheduler.hpp, which includes this header.
class pool_scheduler;

} // namespace arude::exec

namespace arude::exec::detail
{

///
/// Whether a sender is a bulk_chunked or bulk_unchunked sender that completes
/// on a thread pool, and so one pool_domain runs in parallel.
///
/// stdexec::bulk is not matched: stdexec lowers it to bulk_chunked first.
///
/// \tparam TSender The sender.
/// \tparam TEnv The environment of the receiver it is connected to.
///
template<typename TSender, typename TEnv>
concept pool_bulk_sender_c = (std::same_as<stdexec::tag_of_t<TSender>, stdexec::bulk_chunked_t> ||
                              std::same_as<stdexec::tag_of_t<TSender>, stdexec::bulk_unchunked_t>) &&
                             std::same_as<
                               std::remove_cvref_t<std::invoke_result_t<
                                 stdexec::get_completion_scheduler_t<stdexec::set_value_t>,
                                 stdexec::env_of_t<TSender>,
                                 const TEnv&>>,
                               pool_scheduler>;

///
/// The share of a shape one agent covers, when the shape is split as evenly
/// as it goes over a number of agents; the first shape % count agents take
/// one index more than the rest.
///
/// \tparam TShape The shape's type.
/// \param shape The number of indices, greater than 0.
/// \param index The agent, less than count.
/// \param count The number of agents, from 1 up to shape.
/// \return The agent's half-open range [begin, end).
///
template<std::integral TShape>
[[nodiscard]] constexpr auto chunk_bounds(TShape shape, std::size_t index, std::size_t count)
  -> std::pair<TShape, TShape>;

///
/// Everything a bulk operation on a pool needs besides its predecessor's
/// values, gathered when the domain transforms the bulk sender.
///
/// \tparam TFun The function, called with a chunk: (begin, end, values...).
/// \tparam TShape The shape's type.
///
template<typename TFun, typename TShape>
struct bulk_spec
{
  thread_pool* pool = nullptr;      ///< The pool to run on.
  priority prio = priority::normal; ///< The queue the chunks go on.
  TShape shape;                     ///< The number of indices.
  TFun fun;                         ///< Called once per chunk.
  bool parallel = false;            ///< False where the policy asks for one agent.
};

///
/// Adapts the function of stdexec::bulk_unchunked, called once per index, to
/// one called once per chunk.
///
/// \tparam TFun The per-index function: (index, values...).
///
template<typename TFun>
class per_index final
{
public: // Structors
  ///
  /// Ctor.
  /// \param fun The per-index function.
  ///
  explicit per_index(TFun fun) noexcept(std::is_nothrow_move_constructible_v<TFun>);

public: // Operators
  ///
  /// Calls the function for every index of a chunk, in order.
  /// \tparam TShape The shape's type.
  /// \tparam TValues The predecessor's values.
  /// \param begin The first index.
  /// \param end One past the last.
  /// \param values The predecessor's values, passed to every call.
  ///
  template<std::integral TShape, typename... TValues>
  auto operator()(TShape begin, TShape end, TValues&... values) noexcept(
    std::is_nothrow_invocable_v<TFun&, TShape, TValues&...>) -> void;

private: // Variables
  TFun fun_;
};

///
/// One agent's node in a pool's queue: which operation it belongs to, and
/// which chunk it runs.
///
/// \tparam TOperation The bulk operation.
///
template<typename TOperation>
struct bulk_chunk : pool_task
{
  TOperation* operation = nullptr; ///< The operation the chunk belongs to.
  std::size_t index = 0;           ///< The agent, which picks the chunk.
};

///
/// The operation state of a bulk_sender.
///
/// Starting it queues one chunk per agent on the pool. Each agent calls the
/// function with its chunk, unless a stop has been requested or the pool is
/// being destroyed; the last agent to finish completes the receiver: with the
/// values, with the first exception the function threw, or stopped where any
/// chunk was skipped.
///
/// The first agent's node is part of the operation state. The others are
/// allocated on start(); if that fails, the first agent runs the whole shape
/// on its own, so the operation never fails for want of memory.
///
/// \tparam TReceiver The receiver to complete.
/// \tparam TFun The chunked function.
/// \tparam TShape The shape's type.
/// \tparam TValues The predecessor's values, which live in the enclosing
///         let_value's operation state.
///
template<typename TReceiver, typename TFun, typename TShape, typename... TValues>
class bulk_operation final
{
public: // Typedefs
  /// Marks this as an operation state to stdexec.
  // NOLINTNEXTLINE(readability-identifier-naming): stdexec's spelling.
  using operation_state_concept = stdexec::operation_state_tag;

public: // Constants
  /// Whether the function can throw, and so the operation can fail.
  static constexpr auto may_throw = !std::is_nothrow_invocable_v<TFun&, TShape, TShape, TValues&...>;

public: // Structors
  ///
  /// Ctor, which queues nothing yet.
  /// \param spec The pool, shape and function.
  /// \param values The predecessor's values.
  /// \param receiver The receiver to complete.
  ///
  bulk_operation(bulk_spec<TFun, TShape> spec, std::tuple<TValues&...> values, TReceiver receiver) noexcept(
    std::is_nothrow_move_constructible_v<TFun> && std::is_nothrow_move_constructible_v<TReceiver>);

  ///
  /// The pool holds pointers into this, so it stays where it was built.
  ///
  bulk_operation(const bulk_operation&) = delete;

  ///
  /// \see bulk_operation(const bulk_operation&)
  ///
  bulk_operation(bulk_operation&&) = delete;

  ///
  /// Default dtor.
  ///
  ~bulk_operation() noexcept = default;

public: // Operators
  ///
  /// \see bulk_operation(const bulk_operation&)
  ///
  auto operator=(const bulk_operation&) -> bulk_operation& = delete;

  ///
  /// \see bulk_operation(const bulk_operation&)
  ///
  auto operator=(bulk_operation&&) -> bulk_operation& = delete;

public: // Methods
  ///
  /// Queues the chunks, or completes at once where the shape is empty.
  ///
  auto start() noexcept -> void;

private: // Typedefs
  using chunk_t = bulk_chunk<bulk_operation>;

private: // Methods
  ///
  /// The number of agents the shape is split over.
  /// \return 0 for an empty shape, 1 where the policy is not parallel, and
  ///         otherwise the lesser of the shape and the pool's thread count.
  ///
  [[nodiscard]] auto agents_wanted() const noexcept -> std::size_t;

  ///
  /// Runs a chunk; what the pool calls through pool_task::execute.
  /// \param task The chunk, as the pool saw it.
  /// \param stopped Whether the pool is completing it without running it.
  ///
  static auto run_chunk(pool_task& task, bool stopped) noexcept -> void;

  ///
  /// Calls the function with one agent's chunk, and completes the receiver
  /// if it was the last agent.
  /// \param index The agent.
  /// \param stopped Whether the pool is completing it without running it.
  ///
  auto run(std::size_t index, bool stopped) noexcept -> void;

  ///
  /// Calls the function with a chunk and the predecessor's values.
  /// \tparam Index An index into the values, one for each.
  /// \param begin The first index of the chunk.
  /// \param end One past its last.
  /// \param indices Selects the indices.
  /// \throws What the function throws, where it can.
  ///
  template<std::size_t... Index>
  auto call(TShape begin, TShape end, std::index_sequence<Index...> indices) noexcept(!may_throw) -> void;

  ///
  /// Completes the receiver once every agent has finished.
  ///
  auto complete() noexcept -> void;

private: // Variables
  bulk_spec<TFun, TShape> spec_;
  std::tuple<TValues&...> values_;
  TReceiver receiver_;
  chunk_t first_;
  std::vector<chunk_t> others_;
  std::size_t agents_ = 0;
  std::atomic<std::size_t> remaining_ = 0;
  std::atomic<bool> stopped_ = false;
  std::atomic<bool> failed_ = false;
  std::exception_ptr error_;
};

///
/// The sender that runs a bulk function on a pool, once its predecessor's
/// values are known: what bulk_launch hands to let_value.
///
/// \tparam TFun The chunked function.
/// \tparam TShape The shape's type.
/// \tparam TValues The predecessor's values, held by reference.
///
template<typename TFun, typename TShape, typename... TValues>
class bulk_sender final
{
public: // Typedefs
  /// Marks this as a sender to stdexec.
  // NOLINTNEXTLINE(readability-identifier-naming): stdexec's spelling.
  using sender_concept = stdexec::sender_tag;

  /// How it completes: with the values, stopped, or with what the function
  /// threw, where it can throw.
  // NOLINTNEXTLINE(readability-identifier-naming): stdexec's spelling.
  using completion_signatures = std::conditional_t<
    std::is_nothrow_invocable_v<TFun&, TShape, TShape, TValues&...>,
    stdexec::completion_signatures<stdexec::set_value_t(TValues...), stdexec::set_stopped_t()>,
    stdexec::completion_signatures<
      stdexec::set_value_t(TValues...),
      stdexec::set_error_t(std::exception_ptr),
      stdexec::set_stopped_t()>>;

public: // Structors
  ///
  /// Ctor.
  /// \param spec The pool, shape and function.
  /// \param values The predecessor's values, which must outlive the operation.
  ///
  explicit bulk_sender(bulk_spec<TFun, TShape> spec, TValues&... values) noexcept(
    std::is_nothrow_move_constructible_v<TFun>);

public: // Methods
  ///
  /// Connects the sender to a receiver.
  /// \tparam TReceiver The receiver's type.
  /// \param receiver The receiver to complete.
  /// \return The operation state, which queues on start().
  ///
  template<stdexec::receiver TReceiver>
  [[nodiscard]] auto connect(TReceiver receiver) && noexcept(
    std::is_nothrow_move_constructible_v<TFun> && std::is_nothrow_move_constructible_v<TReceiver>)
    -> bulk_operation<TReceiver, TFun, TShape, TValues...>;

private: // Variables
  bulk_spec<TFun, TShape> spec_;
  std::tuple<TValues&...> values_;
};

///
/// What the transformed bulk sender's let_value calls with the predecessor's
/// values: it returns the sender that runs the function over them.
///
/// \tparam TFun The chunked function.
/// \tparam TShape The shape's type.
///
template<typename TFun, typename TShape>
class bulk_launch final
{
public: // Structors
  ///
  /// Ctor.
  /// \param spec The pool, shape and function.
  ///
  explicit bulk_launch(bulk_spec<TFun, TShape> spec) noexcept(std::is_nothrow_move_constructible_v<TFun>);

public: // Operators
  ///
  /// Hands the function on to the sender that runs it; let_value calls this
  /// once.
  /// \tparam TValues The predecessor's values.
  /// \param values The values, kept by let_value for the length of the
  ///        operation.
  /// \return The sender.
  ///
  template<typename... TValues>
  [[nodiscard]] auto operator()(TValues&... values) && noexcept(std::is_nothrow_move_constructible_v<TFun>)
    -> bulk_sender<TFun, TShape, TValues...>;

private: // Variables
  bulk_spec<TFun, TShape> spec_;
};

} // namespace arude::exec::detail

namespace arude::exec
{

///
/// The stdexec domain of an arude::exec::thread_pool's schedulers, which runs
/// stdexec::bulk, bulk_chunked and bulk_unchunked across the pool's threads.
///
/// stdexec asks a sender's completion scheduler for its domain, and lets the
/// domain replace an algorithm with its own. A bulk sender whose predecessor
/// completes on a pool is replaced here: the shape is split into as many
/// chunks as the pool has threads, at most one per index, and the chunks are
/// queued at the scheduler's priority. With stdexec::seq or stdexec::unseq it
/// runs as a single chunk, still on the pool. Nothing is done to any other
/// sender.
///
/// The replacement may complete with set_stopped(), where a stop was requested
/// before a chunk ran or the pool was destroyed first; the chunks that had run
/// by then have run. Where the function throws, the first exception is sent
/// once every chunk has finished.
///
/// \code{.cpp}
/// auto pool = arude::exec::thread_pool{4};
/// auto work = stdexec::schedule(pool.scheduler())
///           | stdexec::bulk(stdexec::par, data.size(), [&](std::size_t i) { data[i] *= 2; });
/// stdexec::sync_wait(std::move(work));
/// \endcode
///
/// \note Derived from stdexec::default_domain, as stdexec's own pool domain
/// is, so that a sender combining a pool with other schedulers, such as
/// when_all, finds a common domain rather than none.
///
class pool_domain final : public stdexec::default_domain
{
public: // Methods
  ///
  /// Replaces a bulk_chunked or bulk_unchunked sender that completes on a pool
  /// with one that runs its function across the pool's threads.
  /// \tparam TSender The bulk sender.
  /// \tparam TEnv The environment of the receiver it is connected to.
  /// \param tag Selects the transform of the completing domain.
  /// \param sender The bulk sender.
  /// \param env The receiver's environment.
  /// \return The replacement: a let_value over the bulk sender's predecessor.
  ///
  template<typename TSender, typename TEnv>
    requires detail::pool_bulk_sender_c<TSender, TEnv>
  [[nodiscard]] static auto
  transform_sender([[maybe_unused]] stdexec::set_value_t tag, TSender&& sender, const TEnv& env);
};

} // namespace arude::exec

namespace arude::exec::detail
{

///
///
template<std::integral TShape>
constexpr auto chunk_bounds(const TShape shape, const std::size_t index, const std::size_t count)
  -> std::pair<TShape, TShape>
{
  using unsigned_t = std::common_type_t<std::make_unsigned_t<TShape>, std::size_t>;
  const auto size = static_cast<unsigned_t>(shape);
  const auto agent = static_cast<unsigned_t>(index);
  const auto base = size / count;
  const auto extra = size % count;
  const auto begin = (agent * base) + std::min(agent, extra);
  const auto end = begin + base + (agent < extra ? unsigned_t{1} : unsigned_t{0});
  return {static_cast<TShape>(begin), static_cast<TShape>(end)};
}

///
///
template<typename TFun>
per_index<TFun>::per_index(TFun fun) noexcept(std::is_nothrow_move_constructible_v<TFun>)
  : fun_{std::move(fun)}
{
}

///
///
template<typename TFun>
template<std::integral TShape, typename... TValues>
auto per_index<TFun>::operator()(TShape begin, const TShape end, TValues&... values) noexcept(
  std::is_nothrow_invocable_v<TFun&, TShape, TValues&...>) -> void
{
  for(; begin != end; ++begin)
  {
    std::invoke(fun_, begin, values...);
  }
}

///
///
template<typename TReceiver, typename TFun, typename TShape, typename... TValues>
bulk_operation<TReceiver, TFun, TShape, TValues...>::bulk_operation(
  bulk_spec<TFun, TShape> spec,
  std::tuple<TValues&...> values,
  TReceiver
    receiver) noexcept(std::is_nothrow_move_constructible_v<TFun> && std::is_nothrow_move_constructible_v<TReceiver>)
  : spec_{std::move(spec)}
  , values_{std::move(values)}
  , receiver_{std::move(receiver)}
  , first_{{.execute = &run_chunk}, this, 0}
{
}

///
///
template<typename TReceiver, typename TFun, typename TShape, typename... TValues>
auto bulk_operation<TReceiver, TFun, TShape, TValues...>::start() noexcept -> void
{
  agents_ = agents_wanted();
  if(agents_ == 0)
  {
    complete();
    return;
  }

  try
  {
    others_.reserve(agents_ - 1);
    for(auto index = std::size_t{1}; index < agents_; ++index)
    {
      others_.push_back(chunk_t{{.execute = &run_chunk}, this, index});
    }
  }
  catch(...)
  {
    // No memory for the other agents' nodes: the first runs the whole shape.
    others_.clear();
    agents_ = 1;
  }
  remaining_.store(agents_, std::memory_order_relaxed);

  // The last chunk queued may complete the operation, and destroy it, before
  // the call queueing it returns; nothing of this is touched after it.
  auto& pool = *spec_.pool;
  const auto prio = spec_.prio;
  auto& first = first_;
  for(auto& chunk : others_)
  {
    pool_access::enqueue(pool, chunk, prio);
  }
  pool_access::enqueue(pool, first, prio);
}

///
///
template<typename TReceiver, typename TFun, typename TShape, typename... TValues>
auto bulk_operation<TReceiver, TFun, TShape, TValues...>::agents_wanted() const noexcept -> std::size_t
{
  if(spec_.shape <= TShape{0})
  {
    return 0;
  }
  if(!spec_.parallel)
  {
    return 1;
  }
  const auto threads = pool_access::thread_count(*spec_.pool);
  return std::cmp_less(spec_.shape, threads) ? static_cast<std::size_t>(spec_.shape) : threads;
}

///
///
template<typename TReceiver, typename TFun, typename TShape, typename... TValues>
auto bulk_operation<TReceiver, TFun, TShape, TValues...>::run_chunk(pool_task& task, const bool stopped) noexcept
  -> void
{
  const auto& chunk = static_cast<chunk_t&>(task);
  chunk.operation->run(chunk.index, stopped);
}

///
///
template<typename TReceiver, typename TFun, typename TShape, typename... TValues>
auto bulk_operation<TReceiver, TFun, TShape, TValues...>::run(const std::size_t index, const bool stopped) noexcept
  -> void
{
  if(stopped || stdexec::get_stop_token(stdexec::get_env(receiver_)).stop_requested())
  {
    stopped_.store(true, std::memory_order_relaxed);
  }
  else
  {
    const auto [begin, end] = chunk_bounds(spec_.shape, index, agents_);
    if constexpr(may_throw)
    {
      try
      {
        call(begin, end, std::index_sequence_for<TValues...>{});
      }
      catch(...)
      {
        if(!failed_.exchange(true, std::memory_order_relaxed))
        {
          error_ = std::current_exception();
        }
      }
    }
    else
    {
      call(begin, end, std::index_sequence_for<TValues...>{});
    }
  }

  // The agent that brings the count to 0 completes; acq_rel makes every other
  // agent's writes, error_ among them, visible to it.
  if(remaining_.fetch_sub(1, std::memory_order_acq_rel) == 1)
  {
    complete();
  }
}

///
///
template<typename TReceiver, typename TFun, typename TShape, typename... TValues>
template<std::size_t... Index>
auto bulk_operation<TReceiver, TFun, TShape, TValues...>::call(
  const TShape begin,
  const TShape end,
  [[maybe_unused]] const std::index_sequence<Index...> indices) noexcept(!may_throw) -> void
{
  std::invoke(spec_.fun, begin, end, std::get<Index>(values_)...);
}

///
///
template<typename TReceiver, typename TFun, typename TShape, typename... TValues>
auto bulk_operation<TReceiver, TFun, TShape, TValues...>::complete() noexcept -> void
{
  if constexpr(may_throw)
  {
    if(failed_.load(std::memory_order_relaxed))
    {
      stdexec::set_error(std::move(receiver_), std::move(error_));
      return;
    }
  }
  if(stopped_.load(std::memory_order_relaxed))
  {
    stdexec::set_stopped(std::move(receiver_));
    return;
  }
  std::apply(
    [this](TValues&... values) -> void { stdexec::set_value(std::move(receiver_), std::move(values)...); }, values_);
}

///
///
template<typename TFun, typename TShape, typename... TValues>
bulk_sender<TFun, TShape, TValues...>::bulk_sender(bulk_spec<TFun, TShape> spec, TValues&... values) noexcept(
  std::is_nothrow_move_constructible_v<TFun>)
  : spec_{std::move(spec)}
  , values_{values...}
{
}

///
///
template<typename TFun, typename TShape, typename... TValues>
template<stdexec::receiver TReceiver>
auto bulk_sender<TFun, TShape, TValues...>::connect(TReceiver receiver) && noexcept(
  std::is_nothrow_move_constructible_v<TFun> && std::is_nothrow_move_constructible_v<TReceiver>)
  -> bulk_operation<TReceiver, TFun, TShape, TValues...>
{
  return bulk_operation<TReceiver, TFun, TShape, TValues...>{std::move(spec_), values_, std::move(receiver)};
}

///
///
template<typename TFun, typename TShape>
bulk_launch<TFun, TShape>::bulk_launch(bulk_spec<TFun, TShape> spec) noexcept(
  std::is_nothrow_move_constructible_v<TFun>)
  : spec_{std::move(spec)}
{
}

///
///
template<typename TFun, typename TShape>
template<typename... TValues>
auto bulk_launch<TFun, TShape>::operator()(TValues&... values) && noexcept(std::is_nothrow_move_constructible_v<TFun>)
  -> bulk_sender<TFun, TShape, TValues...>
{
  return bulk_sender<TFun, TShape, TValues...>{std::move(spec_), values...};
}

} // namespace arude::exec::detail

namespace arude::exec
{

///
///
template<typename TSender, typename TEnv>
  requires detail::pool_bulk_sender_c<TSender, TEnv>
auto pool_domain::transform_sender([[maybe_unused]] const stdexec::set_value_t tag, TSender&& sender, const TEnv& env)
{
  const auto scheduler = stdexec::get_completion_scheduler<stdexec::set_value_t>(stdexec::get_env(sender), env);

  // A bulk sender destructures into its tag, its data and its predecessor,
  // and the data into the policy, the shape and the function. That layout,
  // and the policy wrapper's __get(), are stdexec's; its own pool domain reads
  // them the same way.
  auto&& [bulk_tag, data, child] = std::forward<TSender>(sender);
  auto&& [policy, shape, fun] = data;

  using policy_t = std::remove_cvref_t<decltype(policy.__get())>;
  using shape_t = std::remove_cvref_t<decltype(shape)>;
  using fun_t = std::remove_cvref_t<decltype(fun)>;
  static constexpr auto parallel =
    std::same_as<policy_t, stdexec::parallel_policy> || std::same_as<policy_t, stdexec::parallel_unsequenced_policy>;

  if constexpr(std::same_as<stdexec::tag_of_t<TSender>, stdexec::bulk_chunked_t>)
  {
    using spec_t = detail::bulk_spec<fun_t, shape_t>;
    return stdexec::let_value(
      std::forward_like<TSender>(child),
      detail::bulk_launch<fun_t, shape_t>{
        spec_t{
               .pool = scheduler.pool_,
               .prio = scheduler.priority_,
               .shape = shape,
               .fun = std::forward_like<TSender>(fun),
               .parallel = parallel}
    });
  }
  else
  {
    using spec_t = detail::bulk_spec<detail::per_index<fun_t>, shape_t>;
    return stdexec::let_value(
      std::forward_like<TSender>(child),
      detail::bulk_launch<detail::per_index<fun_t>, shape_t>{
        spec_t{
               .pool = scheduler.pool_,
               .prio = scheduler.priority_,
               .shape = shape,
               .fun = detail::per_index<fun_t>{std::forward_like<TSender>(fun)},
               .parallel = parallel}
    });
  }
}

} // namespace arude::exec
