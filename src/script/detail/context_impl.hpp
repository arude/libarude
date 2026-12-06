///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::script::context::impl_t, the Lua state behind a context, shared by
/// the sources in src/script and seen by nothing outside them: it names Lua's
/// types, which no installed header may.
///
#pragma once

#include "arude/exec/joining_scope.hpp"
#include "arude/script/context.hpp"
#include "arude/script/context_options.hpp"
#include "arude/script/detail/mailbox.hpp"
#include "arude/script/registry.hpp"
#include "arude/script/vfs.hpp"
#include "arude/sigslot/scoped_connection.hpp"
#include "script/detail/debug_hook.hpp"

#include <lauxlib.h>
#include <lua.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <source_location>
#include <string>
#include <string_view>
#include <vector>

namespace arude::script
{

///
/// The Lua state behind a context, with the bookkeeping its budgets need.
///
/// Its address is the allocator's user data and is what the hook finds the
/// budgets through, so it must not move once open() has run; a context holds
/// it behind a pointer for that reason as much as for hiding Lua.
///
class context::impl_t final
{
public: // Typedefs
  ///
  /// What hears about a script failure the context isolated, such as a
  /// callback that raised an error: where it was, and the message with its
  /// traceback.
  ///
  using failure_handler_t = std::function<void(std::string_view where, std::string_view message)>;

public: // Structors / Operators
  ///
  /// Ctor, which only keeps the options; open() creates the state.
  /// \param options The budgets, and what scripts are told about the host.
  ///
  explicit impl_t(context_options options);

  ///
  /// Closes the state.
  ///
  ~impl_t() noexcept;

  impl_t(const impl_t&) = delete;
  impl_t(impl_t&&) = delete;
  auto operator=(const impl_t&) -> impl_t& = delete;
  auto operator=(impl_t&&) -> impl_t& = delete;

public: // Accessors
  ///
  /// \return The options the context was created with.
  ///
  [[nodiscard]] auto options() const -> const context_options&;

  ///
  /// \return The bytes the state holds now.
  ///
  [[nodiscard]] auto memory_used() const -> std::size_t;

  ///
  /// \return The files scripts can reach.
  ///
  [[nodiscard]] auto file_system() -> vfs&;

  ///
  /// \return The files scripts can reach.
  ///
  [[nodiscard]] auto file_system() const -> const vfs&;

  ///
  /// \return The files of the code running now; see
  ///         context::calling_file_system().
  ///
  [[nodiscard]] auto calling_file_system() -> std::shared_ptr<const vfs>;

  ///
  /// Sets the files an addon's code reaches, which calling_file_system()
  /// gives while it runs.
  /// \param owner The addon's id.
  /// \param files Its files; null when it is unloaded.
  ///
  auto owner_files(const std::string& owner, std::shared_ptr<const vfs> files) -> void;

  ///
  /// \param owner An addon's id.
  /// \return The files its code reaches, as owner_files() set them; null for
  ///         an addon that is not loaded.
  ///
  [[nodiscard]] auto files_of(std::string_view owner) const -> std::shared_ptr<const vfs>;

  ///
  /// \return The debugger attached; null for none.
  ///
  [[nodiscard]] auto debugger() const -> detail::debug_hook*;

  ///
  /// Counts the outermost calls into Lua that have begun, so that a debugger
  /// stepping through one can tell when it has ended.
  /// \return The count.
  ///
  [[nodiscard]] auto outermost_calls() const -> std::uint64_t;

  ///
  /// \return What has been bound into the state.
  ///
  [[nodiscard]] auto bindings() -> registry&;

  ///
  /// \return What has been bound into the state.
  ///
  [[nodiscard]] auto bindings() const -> const registry&;

  ///
  /// \return The state.
  ///
  [[nodiscard]] auto state() -> lua_State&;

  ///
  /// \return The way into this context's thread; see detail::mailbox.
  ///
  [[nodiscard]] auto mailbox() const -> const detail::mailbox_sptr_t&;

  ///
  /// Finds the impl_t that owns a state, through the allocator's user data.
  /// \param state A state some impl_t opened.
  /// \return Its owner.
  ///
  [[nodiscard]] static auto owner_of(lua_State& state) -> impl_t&;

public: // Methods
  ///
  /// Attaches a debugger, which is then told of the events it asks for, of
  /// every error a protected call catches, and of what scripts print and
  /// log. Call it on the context's thread, with no Lua running. A debugger
  /// attached already is replaced. A coroutine made while there was no hook
  /// at all, with neither a time limit nor a debugger, stays unseen.
  /// \param debugger The debugger; null to detach.
  ///
  auto attach_debugger(std::shared_ptr<detail::debug_hook> debugger) -> void;

  ///
  /// Stops the deadline of the call running, while a debugger holds it at a
  /// breakpoint; resume_deadline() moves it on by as long as that lasted.
  /// Until then no call times out, so the debugger's own code needs a limit
  /// of its own.
  ///
  auto suspend_deadline() -> void;

  ///
  /// See suspend_deadline().
  ///
  auto resume_deadline() -> void;

  ///
  /// Gives a thread the hook every thread of the context has, with the mask
  /// it has now: for a thread a debugger runs code on, so that its own limit
  /// can stop it.
  /// \param thread The thread.
  ///
  auto hook_thread(lua_State& thread) -> void;

  ///
  /// Marks a call into Lua as begun, starting the deadline if it is the
  /// outermost.
  ///
  auto enter() -> void;

  ///
  /// Marks a call into Lua as ended.
  /// \return Whether the deadline had passed during it.
  ///
  auto leave() -> bool;

  ///
  /// Returns the owner: the id of the addon whose code is running.
  /// \return It, or empty while the host's own scripts run, or none.
  ///
  [[nodiscard]] auto owner() -> std::string;

  ///
  /// Clears the owner, as every outermost call into Lua does as it returns.
  /// Lua sets it, around the calls it makes into an addon's code.
  ///
  auto clear_owner() noexcept -> void;

  ///
  /// Pushes the table whose first field is the owner, which the prelude
  /// hands the ledger.
  ///
  auto push_owner_box() -> void;

  ///
  /// Reports a script failure the context isolated: logs it on the channel
  /// "lua", and tells the failure handler.
  /// \param where What failed, such as "A callback of player.file_loaded".
  /// \param message The error, with its traceback.
  ///
  auto report_failure(std::string_view where, std::string_view message) -> void;

  ///
  /// Sets what hears about isolated failures, besides the log.
  /// \param handler The handler; empty for none.
  ///
  auto failure_handler(failure_handler_t handler) -> void;

  ///
  /// Keeps a connection of a bound signal until the context goes, or until
  /// it is disconnected otherwise. It is released before the state is closed,
  /// so no slot reaches a closed state.
  /// \param connection The connection.
  ///
  auto keep(sigslot::scoped_connection connection) -> void;

  ///
  /// Returns the scope the work bound functions start runs in, which is
  /// stopped and joined before the state is closed.
  /// \return The scope.
  ///
  [[nodiscard]] auto operations() -> exec::joining_scope&;

  ///
  /// Creates the state and prepares its sandbox, in protected mode so that
  /// running out of memory on the way is an exception rather than a panic.
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t script_error::memory if the state cannot be created
  ///         within the memory limit.
  ///
  auto open(std::source_location loc) -> void;

  ///
  /// Pushes the scripts' environment: the table chunks get as their _ENV.
  ///
  auto push_environment() -> void;

  ///
  /// Loads a chunk of text, with the scripts' environment as its _ENV, and
  /// leaves it on the stack as a function.
  /// \param code The source.
  /// \param chunk_name The name errors give it, without Lua's "=" or "@".
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t script_error::syntax if it does not parse or is not
  ///         text; script_error::memory if there is no memory to load it.
  ///
  auto load(std::string_view code, std::string_view chunk_name, std::source_location loc) -> void;

  ///
  /// Runs a chunk and writes what it returns, as the console does: as an
  /// expression if it parses as one, as statements otherwise.
  /// \param code The source.
  /// \param loc The caller, reported by an exception.
  /// \return The results through arude.inspect, separated by ", "; empty if
  ///         there are none.
  /// \throws exception_t As run() does.
  ///
  auto evaluate(std::string_view code, std::source_location loc) -> std::string;

  ///
  /// Calls the function below the arguments on the stack in protected mode,
  /// under the time limit, and leaves the results in its place.
  /// \param arguments How many arguments are above the function.
  /// \param results How many results to keep, or LUA_MULTRET for all.
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t script_error::runtime with the traceback,
  ///         script_error::memory or script_error::timeout. The function and
  ///         its arguments are gone from the stack either way.
  ///
  auto call(int arguments, int results, std::source_location loc) -> void;

  ///
  /// Gives an addon's environment a require and a load of its own: require
  /// loads modules from the addon: mount of files, runs them in the
  /// environment and hands them their name and ns; load gives a chunk the
  /// environment unless given another. Call it in protected mode.
  /// \param state The state.
  /// \param environment The environment's index on the stack.
  /// \param ns The index of the table the addon's files share.
  /// \param files The addon's files.
  /// \param id The addon's id, which names the chunks require loads, as in
  ///        "greeter:addon:/util.lua", so that tracebacks and the debugger
  ///        tell one addon's files from another's.
  ///
  static auto
  equip_environment(lua_State& state, int environment, int ns, std::shared_ptr<vfs> files, std::string_view id) -> void;

private: // Constants
  ///
  /// How many connections keep() holds before it first drops ended ones.
  ///
  static constexpr auto least_prune_size = std::size_t{64};

private: // Types
  ///
  /// Deleter closing a Lua state.
  ///
  struct state_closer final
  {
    ///
    /// Closes the state.
    /// \param state The state; never null.
    ///
    auto operator()(lua_State* state) const noexcept -> void;
  };

private: // Lua callbacks
  ///
  /// The state's allocator: realloc and free, counted against the memory
  /// limit. An allocation beyond the limit fails, which Lua raises as a memory
  /// error; freeing and shrinking never fail, as Lua requires.
  ///
  static auto allocate(void* user_data, void* block, std::size_t old_size, std::size_t new_size) noexcept -> void*;

  ///
  /// The hook of every thread. A line goes to the debugger. A count brings
  /// the thread's mask up to date, since a coroutine keeps the mask it was
  /// made with, goes to the debugger, and checks the deadline.
  ///
  static auto hook(lua_State* state, lua_Debug* debug) -> void;

  ///
  /// Raises "script ran too long" once a call into Lua has passed its
  /// deadline. From then on the hook runs on every instruction and raises
  /// every time, until the outermost call returns, so a script cannot catch
  /// its way past it.
  /// \param state The thread running.
  ///
  auto check_deadline(lua_State& state) -> void;

  ///
  /// \return The events the hook asks for: counts, and whatever the debugger
  ///         attached wants.
  ///
  [[nodiscard]] auto hook_mask() const -> int;

  ///
  /// Sets the hook of the main thread as hook_mask() says, or removes it if
  /// neither a time limit nor a debugger needs it.
  ///
  auto install_hook() -> void;

  ///
  /// The message handler of every protected call: adds a traceback to the
  /// error, turning an error object that is not a string into one.
  ///
  static auto add_traceback(lua_State* state) -> int;

  ///
  /// setmetatable() as scripts see it: Lua's own, refusing a metatable with a
  /// __gc field. Lua runs finalizers with hooks switched off, so the time limit
  /// could not stop one that never returns, and Lua marks a table for
  /// finalization only if __gc is there when setmetatable() is called, so
  /// refusing it here is enough. Its upvalue is Lua's own setmetatable.
  ///
  static auto set_metatable_without_finalizer(lua_State* state) -> int;

  ///
  /// Prepares the sandbox; run in protected mode by open(). Its one argument
  /// is the impl_t, as light userdata.
  ///
  static auto prepare_sandbox(lua_State* state) -> int;

  ///
  /// Runs the prelude, on a state with the base library; run in protected mode
  /// by open(). Its one argument is the impl_t, as light userdata.
  ///
  static auto run_prelude(lua_State* state) -> int;

  ///
  /// require(name) as scripts see it: loads a module from the addon: mount,
  /// name.lua or name/init.lua with the dots of the name as folders, runs it
  /// once with its name and a second value, and keeps what it returns. Its
  /// upvalues are the files to load from, in a box push_require() makes; the
  /// table of loaded modules; the table of modules being loaded, which
  /// catches a module requiring itself; the environment modules run in; the
  /// second value, an addon's ns or nil; and what the chunks' names start
  /// with, an addon's id and ":", or nothing.
  ///
  static auto require_module(lua_State& state) -> int;

  ///
  /// load() as scripts see it: text only, and running in the scripts'
  /// environment unless given another. Its upvalues are Lua's own load and
  /// that environment.
  ///
  static auto load_text_only(lua_State* state) -> int;

private: // Methods
  ///
  /// Pushes a require() loading from files, as require_module() describes.
  /// \param state The state.
  /// \param files The files.
  /// \param environment The index of the environment modules run in.
  /// \param second The index of the second value modules are given.
  /// \param prefix What the chunks' names start with.
  ///
  static auto push_require(
    lua_State& state, std::shared_ptr<vfs> files, int environment, int second, std::string_view prefix) -> void;

  ///
  /// Loads a chunk of text, with the scripts' environment as its _ENV, and
  /// leaves it on the stack as a function, or the error if it does not load.
  /// \param code The source.
  /// \param chunk_name The name errors give it, without Lua's "=" or "@".
  /// \return What luaL_loadbufferx() returned.
  ///
  auto load_status(std::string_view code, std::string_view chunk_name) -> int;

private: // Variables
  context_options options_;
  vfs vfs_;
  registry bindings_;
  std::size_t used_ = 0;
  int depth_ = 0;
  bool timed_out_ = false;
  std::chrono::steady_clock::time_point deadline_;
  std::chrono::steady_clock::time_point suspended_at_;
  bool suspended_ = false;
  std::uint64_t outermost_calls_ = 0;
  std::shared_ptr<detail::debug_hook> debugger_;
  int environment_ = LUA_NOREF;
  int owner_box_ = LUA_NOREF;
  std::map<std::string, std::shared_ptr<const vfs>, std::less<>> owner_files_;
  std::shared_ptr<const vfs> no_files_ = std::make_shared<const vfs>();
  detail::mailbox_sptr_t mailbox_;
  failure_handler_t failure_handler_;
  std::vector<sigslot::scoped_connection> connections_;
  std::size_t prune_size_ = least_prune_size;
  exec::joining_scope operations_;

  // Last, so that it is destroyed first: closing the state runs finalizers,
  // which the hook and the allocator count against the members above.
  std::unique_ptr<lua_State, state_closer> state_;
};

} // namespace arude::script
