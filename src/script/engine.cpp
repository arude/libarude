///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "arude/script/engine.hpp"

#include "arude/exception_report.hpp"
#include "arude/exec/context.hpp"
#include "arude/log.hpp"
#include "arude/pimpl_owner.hpp"
#include "arude/script/context.hpp"
#include "arude/script/detail/mailbox.hpp"
#include "arude/script/gui_dispatcher.hpp"
#include "arude/script/script_error.hpp"
#include "script/detail/context_impl.hpp"

#include <stdexec/execution.hpp>

#include <atomic>
#include <memory>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>

namespace arude::script
{

///
/// The core thread and the core state.
///
class engine::impl_t final
{
public:
  ///
  /// Ctor, which starts the core thread.
  /// \param options The engine's options.
  /// \param core The core state.
  ///
  impl_t(engine_options options, context core);

  impl_t(const impl_t&) = delete;
  impl_t(impl_t&&) = delete;

  ///
  /// Dtor, which closes the core state's mailbox and stops the core thread
  /// before the state goes.
  ///
  ~impl_t() noexcept;

  auto operator=(const impl_t&) -> impl_t& = delete;
  auto operator=(impl_t&&) -> impl_t& = delete;

  ///
  /// \return The options.
  ///
  [[nodiscard]] auto options() const -> const engine_options&;

  ///
  /// \return The core state.
  ///
  [[nodiscard]] auto core() -> context&;

  ///
  /// \return Whether the calling thread is the core thread.
  ///
  [[nodiscard]] auto is_core_thread() const -> bool;

  ///
  /// \return What the engine announces.
  ///
  [[nodiscard]] auto sigs() -> engine_sigs&;

  ///
  /// \return What the engine announces.
  ///
  [[nodiscard]] auto sigs() const -> const engine_sigs&;

  ///
  /// \return Whether stop() has been called.
  ///
  [[nodiscard]] auto stopped() const -> bool;

  ///
  /// Queues work on the core thread.
  /// \param task The work.
  ///
  auto post(task_t task) -> void;

  ///
  /// Stops the core thread.
  /// \param loc The caller, reported by an exception.
  ///
  auto stop(std::source_location loc) -> void;

private:
  ///
  /// Runs one task on the core thread, logging what it throws.
  /// \param task The work.
  ///
  auto run(task_t& task) noexcept -> void;

  ///
  /// Announces an isolated failure through sigs().script_failed. What a slot
  /// throws is logged and goes no further.
  /// \param where What failed.
  /// \param message The error.
  ///
  auto announce_failure(std::string_view where, std::string_view message) noexcept -> void;

  engine_options options_;
  // Ahead of the core state, which announces failures through it until it goes.
  engine_sigs sigs_;
  context core_;
  std::atomic<bool> stopped_ = false;

  // Last, so that it is destroyed first: its dtor stops the thread, and no
  // task may still be running when the state goes.
  exec::context thread_{1};
};

///
///
engine::impl_t::impl_t(engine_options options, context core)
  : options_{std::move(options)}
  , core_{std::move(core)}
{
  auto& owner = context::impl_t::owner_of(core_.state());
  owner.failure_handler(
    [this](const std::string_view where, const std::string_view message) -> void { announce_failure(where, message); });
  // From now on, work other threads post to the core state runs on the core
  // thread, and the core state never runs it on its own.
  owner.mailbox()->attach(
    [this](detail::mailbox::task_t task) -> void
    { post([task = std::move(task)](context& core) mutable -> void { task(core.state()); }); },
    [this] -> bool { return is_core_thread(); },
    options_.gui.get());
}

///
///
engine::impl_t::~impl_t() noexcept
{
  context::impl_t::owner_of(core_.state()).mailbox()->close();
}

///
///
auto engine::impl_t::options() const -> const engine_options&
{
  return options_;
}

///
///
auto engine::impl_t::core() -> context&
{
  return core_;
}

///
///
auto engine::impl_t::is_core_thread() const -> bool
{
  return thread_.is_worker_thread();
}

///
///
auto engine::impl_t::sigs() -> engine_sigs&
{
  return sigs_;
}

///
///
auto engine::impl_t::sigs() const -> const engine_sigs&
{
  return sigs_;
}

///
///
auto engine::impl_t::stopped() const -> bool
{
  return stopped_.load();
}

///
///
auto engine::impl_t::post(task_t task) -> void
{
  // Once the scope is closed, spawn() starts nothing, and the task is dropped
  // with the sender.
  stdexec::spawn(
    stdexec::schedule(thread_.scheduler()) |
      stdexec::then([this, task = std::move(task)] mutable noexcept -> void { run(task); }),
    thread_.scope_token());
}

///
///
auto engine::impl_t::stop(const std::source_location loc) -> void
{
  stopped_.store(true);
  context::impl_t::owner_of(core_.state()).mailbox()->close();
  thread_.shutdown(loc);
}

///
///
auto engine::impl_t::run(task_t& task) noexcept -> void
{
  try
  {
    task(core_);
  }
  catch(...)
  {
    auto report = std::string{};
    try
    {
      report = exception_report();
      ARUDE_LOGE("arude.script", "A task on the core thread failed: {}", report);
    }
    catch(...) // NOLINT(bugprone-empty-catch): nothing left to report through; dropped, as documented.
    {
    }
    announce_failure("A task on the core thread", report);
  }
}

///
///
auto engine::impl_t::announce_failure(const std::string_view where, const std::string_view message) noexcept -> void
{
  try
  {
    sigs_.script_failed(std::string{where}, std::string{message});
  }
  catch(...)
  {
    try
    {
      ARUDE_LOGE("arude.script", "A slot of script_failed threw: {}", exception_report());
    }
    catch(...) // NOLINT(bugprone-empty-catch): nothing left to report through; dropped, as documented.
    {
    }
  }
}

///
///
engine::~engine() = default;

///
///
engine::engine(engine&& other) noexcept = default;

///
///
auto engine::operator=(engine&& other) noexcept -> engine& = default;

///
///
auto engine::start(engine_options options, const std::source_location loc) -> engine
{
  auto core = context::create(options.context, loc);
  return engine{std::make_unique<impl_t>(std::move(options), std::move(core))};
}

///
///
auto engine::options() const -> const engine_options&
{
  return impl().options();
}

///
///
auto engine::sigs() -> engine_sigs&
{
  return impl().sigs();
}

///
///
auto engine::sigs() const -> const engine_sigs&
{
  return impl().sigs();
}

///
///
auto engine::gui() const -> gui_dispatcher*
{
  return impl().options().gui.get();
}

///
///
auto engine::is_core_thread() const -> bool
{
  return impl().is_core_thread();
}

///
///
auto engine::post(task_t task) -> void
{
  impl().post(std::move(task));
}

///
///
auto engine::stop(const std::source_location loc) -> void
{
  impl().stop(loc);
}

///
///
engine::engine(std::unique_ptr<impl_t> impl)
  : pimpl_owner{std::move(impl)}
{
}

///
///
auto engine::check_may_wait(const std::source_location loc) const -> void
{
  if(const auto* const dispatcher = gui(); dispatcher != nullptr && dispatcher->is_gui_thread())
  {
    throw exception_t{
      "the GUI thread must never wait for the core thread; post the work, and send the answer back as a signal",
      script_error::would_block,
      loc};
  }
  if(impl().stopped())
  {
    throw exception_t{"the engine has stopped", script_error::stopped, loc};
  }
}

///
///
auto engine::core() -> context&
{
  return impl().core();
}

} // namespace arude::script
