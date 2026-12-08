///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/pimpl_owner.hpp"
#include "arude/script/context_options.hpp"
#include "arude/script/registry.hpp"
#include "arude/script/vfs.hpp"

#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <source_location>
#include <string>
#include <string_view>

// Only named here, for state(); its definition is in Lua's lua.h, which
// arude/script/bind.hpp includes and this header does not.
struct lua_State;

namespace arude::script
{

///
/// One Lua state, sandboxed, with the budgets its options set.
///
/// Scripts run in an environment of their own, which falls back to the
/// state's globals for reading and keeps what they write. What they can reach
/// is cut down to what is safe for code nobody has vetted:
///
/// - Libraries: the base functions, coroutine, string, table, math and utf8,
///   and an os reduced to time, clock and date. There is no io, debug or
///   package, no dofile, loadfile, collectgarbage or warn, and no string.dump.
/// - The base library, as the global arude: log, inspect, info, time,
///   traceback, enum, table and string. print() writes to the log, on the
///   channel "lua".
/// - require() loads modules from the file system's addon: mount, and from
///   nowhere else.
/// - Everything scripts share is read-only: arude, the libraries and the
///   globals. What a script writes stays in its own environment.
/// - load() accepts text only, never precompiled chunks, since crafted bytecode
///   can break Lua's memory safety. A chunk it loads runs in the scripts'
///   environment unless it is given another.
/// - setmetatable() refuses a metatable with a __gc field. Lua runs finalizers
///   with its debug hooks off, so the time limit could not stop one that never
///   returns.
///
/// \code{.cpp}
/// auto lua = arude::script::context::create();
/// lua.run("greeting = 'hello'", "setup");
/// \endcode
///
/// A host makes its own C++ reachable with the builders of
/// arude/script/bind.hpp, which record what they bind in bindings().
///
/// Lua itself is compiled into libarude, as C++, and nothing of it is visible
/// in this header beyond the name lua_State. Not thread-safe: a context, like
/// the Lua state inside it, is used from one thread at a time.
///
// NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): the copy members come deleted from arude::noncopyable.
class context final : private pimpl_owner<context>
{
public: // Typedefs
  ///
  /// The implementation, defined in src/script; incomplete everywhere else.
  ///
  class impl_t;

public: // Structors / Operators
  ///
  /// Closes the state.
  ///
  ~context();

  ///
  /// Takes over other's state; other may then only be destroyed or assigned
  /// to.
  /// \param other The context to move from.
  ///
  context(context&& other) noexcept;

  ///
  /// Closes this state and takes over other's.
  /// \param other The context to move from.
  /// \return This context.
  ///
  auto operator=(context&& other) noexcept -> context&;

public: // Factories
  ///
  /// Creates a state and prepares its sandbox.
  /// \param options The budgets, and what scripts are told about the host.
  /// \param loc The caller, reported by an exception.
  /// \return The context, ready to run scripts.
  /// \throws exception_t script_error::memory if the state cannot be created
  ///         within options.memory_limit.
  ///
  [[nodiscard]] static auto
  create(context_options options = {}, std::source_location loc = std::source_location::current()) -> context;

public: // Accessors
  ///
  /// Returns the options the context was created with.
  /// \return The options.
  ///
  [[nodiscard]] auto options() const -> const context_options&;

  ///
  /// Returns the files scripts can reach. require() loads modules from its
  /// addon: mount, which the host mounts.
  /// \return The context's file system.
  ///
  [[nodiscard]] auto file_system() -> vfs&;

  ///
  /// \copydoc file_system()
  ///
  [[nodiscard]] auto file_system() const -> const vfs&;

  ///
  /// Returns the files of the code running now: an addon's own, while its
  /// code runs, as an addon_manager gives each addon; file_system()
  /// otherwise. A host function taking a path, checked by .path_param(),
  /// reads or writes it through these, so that "data:/" is the calling
  /// addon's data and a mount it was not granted is out of reach. Call it
  /// from within the bound function, on the context's thread.
  /// \return The files. Shared, so work the function starts may keep them.
  ///
  [[nodiscard]] auto calling_file_system() -> std::shared_ptr<const vfs>;

  ///
  /// Returns the memory the state holds now.
  /// \return Bytes allocated, everything the state holds included.
  ///
  [[nodiscard]] auto memory_used() const -> std::size_t;

  ///
  /// Returns what has been bound into the state, with the builders of
  /// arude/script/bind.hpp: the source of the Lua Language Server stubs.
  /// \return The registry.
  ///
  [[nodiscard]] auto bindings() -> registry&;

  ///
  /// \copydoc bindings()
  ///
  [[nodiscard]] auto bindings() const -> const registry&;

  ///
  /// Returns the Lua state, for the builders of arude/script/bind.hpp. Code
  /// that works on the state directly is outside the sandbox's guarantees:
  /// what it puts in the globals is not read-only, and what it runs is not
  /// under the time limit.
  /// \return The state.
  ///
  [[nodiscard]] auto state() -> lua_State&;

public: // Methods
  ///
  /// Runs a chunk of Lua source in the scripts' environment.
  /// \param code The source; text only.
  /// \param chunk_name The name errors and tracebacks give the chunk.
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t script_error::syntax if the chunk does not parse;
  ///         script_error::runtime if it raises an error, with the traceback;
  ///         script_error::memory or script_error::timeout if it runs over
  ///         its budget.
  ///
  auto
  run(std::string_view code, std::string_view chunk_name, std::source_location loc = std::source_location::current())
    -> void;

  ///
  /// Runs a chunk and writes what it returns, as an interactive console does:
  /// as an expression if it parses as one, so "1 + 1" gives "2", and as
  /// statements otherwise.
  /// \param code The source; text only.
  /// \param loc The caller, reported by an exception.
  /// \return The results as arude.inspect writes them, separated by ", ";
  ///         empty if the chunk returns nothing.
  /// \throws exception_t As run() does. The chunk is named "evaluate".
  ///
  [[nodiscard]] auto evaluate(std::string_view code, std::source_location loc = std::source_location::current())
    -> std::string;

  ///
  /// Runs the work other threads have posted to this context, such as the
  /// Lua callbacks of a signal fired elsewhere. A context on its own runs
  /// such work only here, on the thread that created it; one an engine owns
  /// runs it on the core thread by itself, and this does nothing.
  /// \return How many pieces of work ran.
  ///
  auto run_pending() -> std::size_t;

  ///
  /// Runs the tasks and timers due at or before now, in the order they are
  /// due: arude.tasks.wait() ending, arude.timer.after() and every(). Each
  /// runs under the time limit of its own, and one that fails is reported, as
  /// a failing callback is. One scheduled while this runs waits for the next
  /// call, even if it is due already. Nothing calls this yet but the host,
  /// which can sleep until next_due() in between.
  /// \param now The time, on the clock context_options::clock gives.
  /// \return How many ran.
  ///
  auto run_due(std::chrono::steady_clock::time_point now) -> std::size_t;

  ///
  /// Returns when the next task or timer is due.
  /// \return The time, on the clock context_options::clock gives, or nothing
  ///         if none is waiting on the clock.
  ///
  [[nodiscard]] auto next_due() -> std::optional<std::chrono::steady_clock::time_point>;

private: // Structors
  ///
  /// Takes over a prepared state.
  /// \param impl The state.
  ///
  explicit context(std::unique_ptr<impl_t> impl);
};

} // namespace arude::script
