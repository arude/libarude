///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::script::engine, which runs the core Lua state on a thread of its
/// own, arude::script::engine_options, how it is started, and
/// arude::script::engine_sigs, what it announces.
///
#pragma once

#include "arude/detail/move_only_function.hpp"
#include "arude/pimpl_owner.hpp"
#include "arude/script/context.hpp"
#include "arude/script/context_options.hpp"
#include "arude/script/gui_dispatcher.hpp"
#include "arude/script/script_error.hpp"
#include "arude/sigslot/collector.hpp"
#include "arude/sigslot/sig.hpp"
#include "arude/sigslot/thread_policy.hpp"

#include <chrono>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <source_location>
#include <string>
#include <type_traits>
#include <utility>

namespace arude::script
{

///
/// How an engine is started.
///
struct engine_options final
{
  ///
  /// How long call() waits for the core thread by default.
  ///
  static constexpr auto default_call_timeout = std::chrono::milliseconds{1000};

  ///
  /// The core state's budgets, and what scripts are told about the host.
  ///
  context_options context;

  ///
  /// How the host's GUI thread is reached; may be empty for a host without
  /// one.
  ///
  std::shared_ptr<gui_dispatcher> gui;

  ///
  /// How long call() waits for the core thread before giving up.
  ///
  std::chrono::milliseconds call_timeout = default_call_timeout;
};

///
/// What an engine announces, through engine::sigs(). Each is emitted on the
/// core thread; connecting is safe from any thread.
///
struct engine_sigs final
{
  ///
  /// A failure the engine isolated, after it has been logged: a script
  /// callback or a signal's delivery that raised an error, or a task on the
  /// core thread that threw. Called with what failed, such as "A callback of
  /// player.sigs.file_loaded", and the error with its traceback.
  ///
  sigslot::sig<void(std::string, std::string), sigslot::discard, sigslot::multi_thread> script_failed;
};

///
/// The core Lua state, on a thread of its own.
///
/// Every script runs on the engine's core thread, so the Lua state is never
/// touched by two threads at once, and anything else that wants it posts
/// work there:
///
/// \code{.cpp}
/// auto lua = arude::script::engine::start();
/// lua.post([](arude::script::context& core) -> void { core.run("greeting = 'hello'", "setup"); });
/// const auto greeting = lua.call([](arude::script::context& core) -> std::string { return core.evaluate("greeting");
/// });
/// \endcode
///
/// Waiting goes one way only, so two threads can never wait for each other:
///
/// - The GUI thread never waits for the core thread: call() refuses there.
///   It posts, and gets its answer back as a signal.
/// - The core thread never waits for the GUI thread.
/// - Any other thread may wait, through call(), but never for longer than
///   engine_options::call_timeout.
///
/// A task that throws has its exception logged on the channel "arude.script",
/// and announced through sigs().script_failed, and the core thread carries on
/// with the next. Should the logging or a slot throw, that report is dropped.
///
// NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): the copy members come deleted from arude::noncopyable.
class engine final : private pimpl_owner<engine>
{
public: // Typedefs
  ///
  /// The implementation, defined in src/script; incomplete everywhere else.
  ///
  class impl_t;

  ///
  /// Work for the core thread, given the core state.
  ///
  using task_t = arude::detail::move_only_function_t<void(context&)>;

public: // Structors / Operators
  ///
  /// Stops the engine as stop() does, then closes the core state. Must not be
  /// called from the core thread.
  ///
  ~engine();

  ///
  /// Takes over other's core thread and state; other may then only be
  /// destroyed or assigned to.
  /// \param other The engine to move from.
  ///
  engine(engine&& other) noexcept;

  ///
  /// Stops this engine and takes over other's core thread and state.
  /// \param other The engine to move from.
  /// \return This engine.
  ///
  auto operator=(engine&& other) noexcept -> engine&;

public: // Factories
  ///
  /// Creates the core state and starts the core thread.
  /// \param options The state's budgets, the GUI dispatcher and the call
  ///        timeout.
  /// \param loc The caller, reported by an exception.
  /// \return The running engine.
  /// \throws exception_t As context::create() does.
  /// \throws std::system_error If the thread cannot be started.
  ///
  [[nodiscard]] static auto
  start(engine_options options = {}, std::source_location loc = std::source_location::current()) -> engine;

public: // Accessors
  ///
  /// Returns the options the engine was started with.
  /// \return The options.
  ///
  [[nodiscard]] auto options() const -> const engine_options&;

  ///
  /// Returns the GUI dispatcher.
  /// \return The dispatcher, or nullptr for a host without one.
  ///
  [[nodiscard]] auto gui() const -> gui_dispatcher*;

  ///
  /// Says whether the calling thread is the core thread.
  /// \return Whether it is.
  ///
  [[nodiscard]] auto is_core_thread() const -> bool;

  ///
  /// Returns what the engine announces. It stays with the engine's core
  /// thread and state, so it moves with them.
  /// \return The signals.
  ///
  [[nodiscard]] auto sigs() -> engine_sigs&;

  ///
  /// Returns what the engine announces.
  /// \return The signals.
  ///
  [[nodiscard]] auto sigs() const -> const engine_sigs&;

public: // Methods
  ///
  /// Queues work for the core thread and returns at once. Tasks run one at a
  /// time, in the order they were posted. Safe to call from any thread; once
  /// the engine has stopped, the task is dropped without running.
  /// \param task The work.
  ///
  auto post(task_t task) -> void;

  ///
  /// Runs work on the core thread and waits for its result: at once, if the
  /// calling thread is the core thread; otherwise for at most the call
  /// timeout.
  /// \tparam F The work's type, called with the core state.
  /// \param function The work.
  /// \param loc The caller, reported by an exception.
  /// \return What function returns.
  /// \throws exception_t script_error::would_block on the GUI thread, which
  ///         must post instead; script_error::timeout if the result did not
  ///         arrive in time, in which case the work may still run later and
  ///         its result is dropped; script_error::stopped once the engine has
  ///         stopped. Whatever function throws is thrown here.
  ///
  template<typename F>
  auto call(F&& function, std::source_location loc = std::source_location::current())
    -> std::invoke_result_t<F&, context&>;

  ///
  /// Stops the core thread: work that has not started is dropped, and the
  /// task that is running is waited for. Calling it again does nothing. Must
  /// not be called from the core thread.
  /// \param loc The caller, reported by an exception.
  /// \throws arude::exception If called from the core thread.
  ///
  auto stop(std::source_location loc = std::source_location::current()) -> void;

private: // Structors
  ///
  /// Takes over a started core thread and state.
  /// \param impl The engine's implementation.
  ///
  explicit engine(std::unique_ptr<impl_t> impl);

private: // Methods
  ///
  /// Throws unless the calling thread may wait for the core thread.
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t script_error::would_block on the GUI thread;
  ///         script_error::stopped once the engine has stopped.
  ///
  auto check_may_wait(std::source_location loc) const -> void;

  ///
  /// Returns the core state, for work that is already on the core thread.
  /// \return The state.
  ///
  [[nodiscard]] auto core() -> context&;
};

///
///
template<typename F>
auto engine::call(F&& function, const std::source_location loc) -> std::invoke_result_t<F&, context&>
{
  using result_t = std::invoke_result_t<F&, context&>;
  if(is_core_thread())
  {
    return function(core());
  }
  check_may_wait(loc);

  const auto promise = std::make_shared<std::promise<result_t>>();
  auto result = promise->get_future();
  post(
    [promise, work = std::forward<F>(function)](context& core) mutable -> void
    {
      try
      {
        if constexpr(std::is_void_v<result_t>)
        {
          work(core);
          promise->set_value();
        }
        else
        {
          promise->set_value(work(core));
        }
      }
      catch(...)
      {
        promise->set_exception(std::current_exception());
      }
    });
  if(result.wait_for(options().call_timeout) != std::future_status::ready)
  {
    throw exception_t{"a call to the core thread timed out", script_error::timeout, loc};
  }
  try
  {
    return result.get();
  }
  // The engine stopped after the check above, and dropped the work before it
  // ran, which destroyed the promise unfulfilled.
  catch(const std::future_error&)
  {
    throw exception_t{"the engine stopped before the call could run", script_error::stopped, loc};
  }
}

} // namespace arude::script
