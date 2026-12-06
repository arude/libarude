///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "script/detail/context_impl.hpp"

#include "arude/exec/joining_scope.hpp"
#include "arude/log.hpp"
#include "arude/script/context.hpp"
#include "arude/script/context_options.hpp"
#include "arude/script/detail/binding.hpp"
#include "arude/script/detail/mailbox.hpp"
#include "arude/script/registry.hpp"
#include "arude/script/script_error.hpp"
#include "arude/script/vfs.hpp"
#include "arude/sigslot/scoped_connection.hpp"
#include "script/detail/debug_hook.hpp"
#include "script/detail/files_box.hpp"
#include "script/detail/guarded.hpp"
#include "script/lib/base_library.hpp"
#include "script/lib/embedded_lua.hpp"

#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <memory>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace arude::script
{
namespace
{

// How many VM instructions run between two looks at the deadline: rarely
// enough to cost next to nothing, often enough that a script is stopped well
// within a millisecond of it.
inline constexpr auto deadline_check_interval = 1000;

// The libraries scripts get. io, debug and package, which brings require, are
// left out altogether; os is opened only to be cut down to what is harmless.
inline constexpr auto sandbox_libraries = static_cast<int>(
  unsigned{LUA_GLIBK} |
  unsigned{LUA_COLIBK} |
  unsigned{LUA_MATHLIBK} |
  unsigned{LUA_OSLIBK} |
  unsigned{LUA_STRLIBK} |
  unsigned{LUA_TABLIBK} |
  unsigned{LUA_UTF8LIBK});

///
/// \param state The state.
/// \param index Where the value is.
/// \return The value as text: an error, which Lua's own errors always are, or
///         a result already turned into a string.
///
auto text_at(lua_State& state, const int index) -> std::string
{
  const auto* const text = lua_tostring(&state, index);
  return text == nullptr ? std::string{"(error object is not a string)"} : std::string{text};
}

///
/// \param status What lua_pcall() returned, other than LUA_OK.
/// \param timed_out Whether the call ran past its deadline.
/// \return The error to report.
///
auto error_of(const int status, const bool timed_out) -> script_error
{
  if(status == LUA_ERRMEM)
  {
    return script_error::memory;
  }
  return timed_out ? script_error::timeout : script_error::runtime;
}

///
/// Puts the stack back to the height it had when this was made, however the
/// scope is left.
///
class stack_restorer final
{
public:
  ///
  /// Ctor, noting the height.
  /// \param state The state.
  ///
  explicit stack_restorer(lua_State& state);

  stack_restorer(const stack_restorer&) = delete;
  stack_restorer(stack_restorer&&) = delete;

  ///
  /// Dtor, putting the height back.
  ///
  ~stack_restorer() noexcept;

  auto operator=(const stack_restorer&) -> stack_restorer& = delete;
  auto operator=(stack_restorer&&) -> stack_restorer& = delete;

private:
  lua_State* state_;
  int top_;
};

///
///
stack_restorer::stack_restorer(lua_State& state)
  : state_{&state}
  , top_{lua_gettop(&state)}
{
}

///
///
stack_restorer::~stack_restorer() noexcept
{
  lua_settop(state_, top_);
}

///
/// Writes every argument through arude.inspect and joins them with ", ".
/// \param state The calling state.
/// \return 1: the text.
///
auto join_inspected(lua_State& state) -> int
{
  auto text = std::string{};
  const auto count = lua_gettop(&state);
  for(auto index = 1; index <= count; ++index)
  {
    if(index > 1)
    {
      text.append(", ");
    }
    text.append(detail::inspect(state, index, detail::inspect_options{}));
  }
  lua_pushlstring(&state, text.data(), text.size());
  return 1;
}

///
/// load_module(name, ...): loads an embedded Lua file and runs it with the
/// remaining arguments, in the scripts' environment, which is the function's
/// upvalue. Only ever given to the prelude.
/// \param state The calling state.
/// \return Everything the file returns.
///
auto load_module(lua_State* const state) -> int
{
  auto size = std::size_t{0};
  const auto* const name = luaL_checklstring(state, 1, &size);
  const auto chunks = detail::embedded_chunks();
  const auto chunk = std::ranges::find(chunks, std::string_view{name, size}, &detail::embedded_chunk::name);
  if(chunk == chunks.end())
  {
    lua_pushstring(state, "no embedded Lua file of that name");
    return lua_error(state);
  }
  const auto chunk_name = std::string{"@"}.append(chunk->path);
  if(luaL_loadbufferx(state, chunk->source.data(), chunk->source.size(), chunk_name.c_str(), "t") != LUA_OK)
  {
    return lua_error(state);
  }
  lua_pushvalue(state, lua_upvalueindex(1));
  lua_setupvalue(state, -2, 1);
  lua_replace(state, 1);
  lua_call(state, lua_gettop(state) - 1, LUA_MULTRET);
  return lua_gettop(state);
}

} // namespace

///
///
context::impl_t::impl_t(context_options options)
  : options_{std::move(options)}
{
}

///
///
context::impl_t::~impl_t() noexcept
{
  // First, so that nothing arriving from another thread reaches the state
  // while it is being torn down.
  if(mailbox_)
  {
    mailbox_->close();
  }
  // Then the bound signals, whose slots would otherwise deliver to the state
  // on the context's own thread.
  connections_.clear();
  // And the work bound functions started, whose completions the closed
  // mailbox now drops.
  operations_.request_stop();
  operations_.join();
}

///
///
auto context::impl_t::options() const -> const context_options&
{
  return options_;
}

///
///
auto context::impl_t::memory_used() const -> std::size_t
{
  return used_;
}

///
///
auto context::impl_t::file_system() -> vfs&
{
  return vfs_;
}

///
///
auto context::impl_t::file_system() const -> const vfs&
{
  return vfs_;
}

///
///
auto context::impl_t::calling_file_system() -> std::shared_ptr<const vfs>
{
  const auto id = owner();
  if(id.empty())
  {
    // The context outlives whatever is handed this, so it owns nothing.
    return std::shared_ptr<const vfs>{std::shared_ptr<const vfs>{}, &vfs_};
  }
  // An owner with no files is one the manager has let go of: it reaches
  // nothing.
  const auto found = owner_files_.find(id);
  return found == owner_files_.end() ? no_files_ : found->second;
}

///
///
auto context::impl_t::owner_files(const std::string& owner, std::shared_ptr<const vfs> files) -> void
{
  if(files)
  {
    owner_files_.insert_or_assign(owner, std::move(files));
  }
  else
  {
    owner_files_.erase(owner);
  }
}

///
///
auto context::impl_t::files_of(const std::string_view owner) const -> std::shared_ptr<const vfs>
{
  const auto found = owner_files_.find(owner);
  return found == owner_files_.end() ? nullptr : found->second;
}

///
///
auto context::impl_t::debugger() const -> detail::debug_hook*
{
  return debugger_.get();
}

///
///
auto context::impl_t::outermost_calls() const -> std::uint64_t
{
  return outermost_calls_;
}

///
///
auto context::impl_t::bindings() -> registry&
{
  return bindings_;
}

///
///
auto context::impl_t::bindings() const -> const registry&
{
  return bindings_;
}

///
///
auto context::impl_t::state() -> lua_State&
{
  return *state_;
}

///
///
auto context::impl_t::mailbox() const -> const detail::mailbox_sptr_t&
{
  return mailbox_;
}

///
///
auto context::impl_t::owner_of(lua_State& state) -> impl_t&
{
  auto* user_data = static_cast<void*>(nullptr);
  lua_getallocf(&state, &user_data);
  return *static_cast<impl_t*>(user_data);
}

///
///
auto context::impl_t::enter() -> void
{
  if(depth_ == 0)
  {
    deadline_ = std::chrono::steady_clock::now() + options_.time_limit;
    ++outermost_calls_;
    // The main thread's mask, up to date with what the debugger wants now.
    if(debugger_ != nullptr)
    {
      install_hook();
    }
  }
  ++depth_;
}

///
///
auto context::impl_t::leave() -> bool
{
  const auto timed_out = timed_out_;
  --depth_;
  if(depth_ == 0 && timed_out_)
  {
    timed_out_ = false;
    install_hook();
  }
  if(depth_ == 0)
  {
    clear_owner();
  }
  return timed_out;
}

///
///
auto context::impl_t::owner() -> std::string
{
  auto* const state = state_.get();
  if(owner_box_ == LUA_NOREF || lua_checkstack(state, 2) == 0)
  {
    return {};
  }
  lua_rawgeti(state, LUA_REGISTRYINDEX, owner_box_);
  lua_rawgeti(state, -1, 1);
  auto size = std::size_t{0};
  const auto* const text = lua_type(state, -1) == LUA_TSTRING ? lua_tolstring(state, -1, &size) : nullptr;
  auto id = text == nullptr ? std::string{} : std::string{text, size};
  lua_pop(state, 2);
  return id;
}

///
///
auto context::impl_t::clear_owner() noexcept -> void
{
  // Setting a field that exists to nil allocates nothing, so nothing here can
  // raise; this runs as calls return, outside protected mode.
  auto* const state = state_.get();
  if(owner_box_ == LUA_NOREF || lua_checkstack(state, 2) == 0)
  {
    return;
  }
  lua_rawgeti(state, LUA_REGISTRYINDEX, owner_box_);
  lua_pushnil(state);
  lua_rawseti(state, -2, 1);
  lua_pop(state, 1);
}

///
///
auto context::impl_t::push_owner_box() -> void
{
  lua_rawgeti(state_.get(), LUA_REGISTRYINDEX, owner_box_);
}

///
///
auto context::impl_t::report_failure(const std::string_view where, const std::string_view message) -> void
{
  log(log_level::error, "lua", std::format("{} failed: {}", where, message));
  if(failure_handler_)
  {
    failure_handler_(where, message);
  }
}

///
///
auto context::impl_t::failure_handler(failure_handler_t handler) -> void
{
  failure_handler_ = std::move(handler);
}

///
///
auto context::impl_t::keep(sigslot::scoped_connection connection) -> void
{
  // Connections an async function made end when its operation finishes, so
  // the ended ones are dropped whenever the list has doubled since the last
  // time, which keeps it in proportion to the live ones at constant cost.
  if(connections_.size() >= prune_size_)
  {
    std::erase_if(connections_, [](const sigslot::scoped_connection& kept) -> bool { return !kept.get().connected(); });
    prune_size_ = std::max(least_prune_size, connections_.size() * 2);
  }
  connections_.push_back(std::move(connection));
}

///
///
auto context::impl_t::operations() -> exec::joining_scope&
{
  return operations_;
}

///
///
auto context::impl_t::open(const std::source_location loc) -> void
{
  state_.reset(lua_newstate(&allocate, this, luaL_makeseed(nullptr)));
  if(!state_)
  {
    throw exception_t{"cannot create a Lua state within the memory limit", script_error::memory, loc};
  }
  install_hook();
  mailbox_ = std::make_shared<detail::mailbox>(*state_);
  lua_pushcfunction(state_.get(), &prepare_sandbox);
  lua_pushlightuserdata(state_.get(), this);
  call(1, 0, loc);

  // Outside protected mode: each step of the registration protects itself,
  // and a C++ exception thrown through lua_pcall() would lose its message.
  detail::register_base_library(*state_, options_);

  lua_pushcfunction(state_.get(), &run_prelude);
  lua_pushlightuserdata(state_.get(), this);
  call(1, 0, loc);
}

///
///
auto context::impl_t::push_environment() -> void
{
  lua_rawgeti(state_.get(), LUA_REGISTRYINDEX, environment_);
}

///
///
auto context::impl_t::load(
  const std::string_view code, const std::string_view chunk_name, const std::source_location loc) -> void
{
  if(const auto status = load_status(code, chunk_name); status != LUA_OK)
  {
    auto* const state = state_.get();
    auto message = text_at(*state, -1);
    lua_pop(state, 1);
    throw exception_t{std::move(message), status == LUA_ERRMEM ? script_error::memory : script_error::syntax, loc};
  }
}

///
///
auto context::impl_t::evaluate(const std::string_view code, const std::source_location loc) -> std::string
{
  auto* const state = state_.get();
  const auto restorer = stack_restorer{*state};
  lua_pushcfunction(state, &detail::guarded<&join_inspected>);
  const auto base = lua_gettop(state);
  if(load_status(std::string{"return "}.append(code), "evaluate") != LUA_OK)
  {
    lua_pop(state, 1);
    load(code, "evaluate", loc);
  }
  call(0, LUA_MULTRET, loc);
  call(lua_gettop(state) - base, 1, loc);
  return text_at(*state, -1);
}

///
///
auto context::impl_t::call(const int arguments, const int results, const std::source_location loc) -> void
{
  auto* const state = state_.get();
  const auto handler = lua_gettop(state) - arguments;
  lua_pushcfunction(state, &add_traceback);
  lua_insert(state, handler);
  enter();
  const auto status = lua_pcall(state, arguments, results, handler);
  const auto timed_out = leave();
  if(status == LUA_OK)
  {
    lua_remove(state, handler);
    return;
  }
  auto message = text_at(*state, -1);
  lua_settop(state, handler - 1);
  throw exception_t{std::move(message), error_of(status, timed_out), loc};
}

///
///
auto context::impl_t::state_closer::operator()(lua_State* const state) const noexcept -> void
{
  lua_close(state);
}

///
///
auto context::impl_t::allocate(
  void* const user_data, void* const block, const std::size_t old_size, const std::size_t new_size) noexcept -> void*
{
  auto& self = *static_cast<impl_t*>(user_data);
  // For a new block, Lua passes the kind of object in old_size, not a size.
  const auto held = block == nullptr ? std::size_t{0} : old_size;
  if(new_size == 0)
  {
    std::free(block); // NOLINT(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory): Lua's allocator contract
                      // is realloc's and free's.
    self.used_ -= held;
    return nullptr;
  }
  const auto limit = self.options_.memory_limit;
  if(new_size > held && limit != 0 && self.used_ - held + new_size > limit)
  {
    return nullptr;
  }
  auto* const resized =
    std::realloc(block, new_size); // NOLINT(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory): as above.
  if(resized != nullptr)
  {
    self.used_ = self.used_ - held + new_size;
  }
  return resized;
}

///
///
auto context::impl_t::hook(lua_State* const state, lua_Debug* const debug) -> void
{
  auto& self = owner_of(*state);
  if(debug->event != LUA_HOOKCOUNT)
  {
    if(self.debugger_ != nullptr)
    {
      self.debugger_->event(*state, *debug);
    }
    return;
  }
  // A coroutine made before the debugger changed what it wants still has the
  // mask it was made with; a timed-out call has a mask of its own until it
  // unwinds.
  if(!self.timed_out_ && lua_gethookmask(state) != self.hook_mask())
  {
    lua_sethook(state, &hook, self.hook_mask(), deadline_check_interval);
  }
  if(self.debugger_ != nullptr)
  {
    self.debugger_->event(*state, *debug);
  }
  self.check_deadline(*state);
}

///
///
auto context::impl_t::check_deadline(lua_State& lua_state) -> void
{
  auto* const state = &lua_state;
  if(options_.time_limit == std::chrono::milliseconds::zero() ||
     depth_ == 0 ||
     suspended_ ||
     std::chrono::steady_clock::now() < deadline_)
  {
    return;
  }
  // From here on the hook runs on every instruction, on this thread and on
  // the main one, which is what a coroutine's error returns to. A script that
  // catches the error with pcall cannot then run a single instruction outside
  // the pcall before the error is raised again, so it unwinds level by level
  // to the outermost call. Checking only every so often, the error would land
  // inside the inner pcall time after time and a loop around it would never
  // end. A coroutine the error is raised in cannot survive it, since every
  // instruction it runs raises again, so only the main thread is still alive
  // to be set back, which leave() does.
  timed_out_ = true;
  lua_sethook(state, &hook, LUA_MASKCOUNT, 1);
  lua_sethook(state_.get(), &hook, LUA_MASKCOUNT, 1);
  lua_pushstring(state, "script ran too long");
  lua_error(state);
}

///
///
auto context::impl_t::hook_mask() const -> int
{
  return LUA_MASKCOUNT | (debugger_ == nullptr ? 0 : debugger_->events());
}

///
///
auto context::impl_t::install_hook() -> void
{
  if(debugger_ == nullptr && options_.time_limit == std::chrono::milliseconds::zero())
  {
    lua_sethook(state_.get(), nullptr, 0, 0);
    return;
  }
  lua_sethook(state_.get(), &hook, hook_mask(), deadline_check_interval);
}

///
///
auto context::impl_t::attach_debugger(std::shared_ptr<detail::debug_hook> debugger) -> void
{
  debugger_ = std::move(debugger);
  install_hook();
}

///
///
auto context::impl_t::suspend_deadline() -> void
{
  suspended_at_ = std::chrono::steady_clock::now();
  suspended_ = true;
}

///
///
auto context::impl_t::resume_deadline() -> void
{
  deadline_ += std::chrono::steady_clock::now() - suspended_at_;
  suspended_ = false;
}

///
///
auto context::impl_t::hook_thread(lua_State& thread) -> void
{
  lua_sethook(&thread, &hook, hook_mask(), deadline_check_interval);
}

///
///
auto context::impl_t::add_traceback(lua_State* const state) -> int
{
  // While the frames that raised the error are still there to look at.
  if(auto* const debugger = owner_of(*state).debugger(); debugger != nullptr)
  {
    debugger->error(*state);
  }
  luaL_traceback(state, state, luaL_tolstring(state, 1, nullptr), 1);
  return 1;
}

///
///
auto context::impl_t::set_metatable_without_finalizer(lua_State* const state) -> int
{
  lua_settop(state, 2);
  lua_pushstring(state, "__gc");
  const auto finalizer = lua_type(state, 2) == LUA_TTABLE && lua_rawget(state, 2) != LUA_TNIL;
  if(finalizer)
  {
    lua_pushstring(state, "__gc is not available to scripts");
    return lua_error(state);
  }
  lua_settop(state, 2);
  lua_pushvalue(state, lua_upvalueindex(1));
  lua_insert(state, 1);
  lua_call(state, 2, 1);
  return 1;
}

///
///
auto context::impl_t::prepare_sandbox(lua_State* const state) -> int
{
  auto& self = *static_cast<impl_t*>(lua_touserdata(state, 1));
  luaL_openselectedlibs(state, sandbox_libraries, 0);

  // Each of these reaches the file system or the collector, which scripts
  // have no business with; warn() writes to stderr, and arude.log.warn is
  // there instead.
  for(const auto* const name : {"dofile", "loadfile", "collectgarbage", "warn"})
  {
    lua_pushnil(state);
    lua_setglobal(state, name);
  }

  // Bytecode is never loaded, so there is nothing to make it for.
  lua_getglobal(state, "string");
  lua_pushnil(state);
  lua_setfield(state, -2, "dump");
  lua_pop(state, 1);

  // os, cut down to telling the time.
  lua_getglobal(state, "os");
  lua_createtable(state, 0, 3);
  for(const auto* const name : {"clock", "date", "time"})
  {
    lua_getfield(state, -2, name);
    lua_setfield(state, -2, name);
  }
  lua_setglobal(state, "os");
  lua_pop(state, 1);

  // The scripts' environment: reads fall back to the globals, writes stay in
  // the environment.
  lua_createtable(state, 0, 0);
  lua_createtable(state, 0, 1);
  lua_pushglobaltable(state);
  lua_setfield(state, -2, "__index");
  lua_setmetatable(state, -2);
  self.environment_ = luaL_ref(state, LUA_REGISTRYINDEX);

  // Created with its slot, so setting the owner never allocates.
  lua_createtable(state, 1, 0);
  self.owner_box_ = luaL_ref(state, LUA_REGISTRYINDEX);

  lua_getglobal(state, "setmetatable");
  lua_pushcclosure(state, &set_metatable_without_finalizer, 1);
  lua_setglobal(state, "setmetatable");

  detail::register_files_box(*state);

  // The context's own files, which it outlives every closure of: a
  // shared_ptr made with the aliasing constructor from an empty one owns
  // nothing.
  self.push_environment();
  lua_pushnil(state);
  push_require(*state, std::shared_ptr<vfs>{std::shared_ptr<vfs>{}, &self.vfs_}, -2, -1, {});
  lua_setglobal(state, "require");
  lua_pop(state, 2);

  lua_getglobal(state, "load");
  self.push_environment();
  lua_pushcclosure(state, &load_text_only, 2);
  lua_setglobal(state, "load");

  return 0;
}

///
///
auto context::impl_t::run_prelude(lua_State* const state) -> int
{
  auto& self = *static_cast<impl_t*>(lua_touserdata(state, 1));

  // The prelude adds the parts written in Lua and then makes everything
  // shared read-only. It is given the loader, the set of read-only tables,
  // the table holding arude's members, since arude itself refuses writes,
  // and the internal table, which hands values between C++ and Lua.
  self.push_environment();
  lua_pushcclosure(state, &load_module, 1);
  lua_pushvalue(state, -1);
  lua_pushstring(state, "prelude");
  lua_pushvalue(state, -3);
  detail::push_frozen_set(*state);
  lua_getglobal(state, "arude");
  detail::push_module_values(*state, -1);
  lua_remove(state, -2);
  detail::push_internal_table(*state);
  self.push_owner_box();
  lua_setfield(state, -2, "owner_box");
  detail::push_vfs_functions(*state, std::shared_ptr<vfs>{std::shared_ptr<vfs>{}, &self.vfs_});
  lua_setfield(state, -2, "vfs");
  lua_call(state, 5, 0);
  lua_pop(state, 1);
  return 0;
}

///
///
auto context::impl_t::equip_environment(
  lua_State& state, const int environment, const int ns, std::shared_ptr<vfs> files, const std::string_view id) -> void
{
  const auto table = lua_absindex(&state, environment);
  push_require(state, std::move(files), table, ns, std::format("{}:", id));
  lua_setfield(&state, table, "require");

  // Lua's own load is the first upvalue of the one scripts see.
  lua_getglobal(&state, "load");
  lua_getupvalue(&state, -1, 1);
  lua_remove(&state, -2);
  lua_pushvalue(&state, table);
  lua_pushcclosure(&state, &load_text_only, 2);
  lua_setfield(&state, table, "load");
}

///
///
auto context::impl_t::require_module(lua_State& state) -> int
{
  auto size = std::size_t{0};
  const auto* const text = luaL_checklstring(&state, 1, &size);
  const auto name = std::string_view{text, size};
  const auto valid =
    !name.empty() &&
    name.front() != '.' &&
    name.back() != '.' &&
    !name.contains("..") &&
    std::ranges::all_of(
      name,
      [](const char c) -> bool
      { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.'; });
  auto relative = std::string{name};
  std::ranges::replace(relative, '.', '/');
  const auto candidates =
    std::array{std::format("addon:/{}.lua", relative), std::format("addon:/{}/init.lua", relative)};
  if(!valid || !vfs::is_valid_path(candidates.front()))
  {
    return luaL_argerror(&state, 1, "not a module name: letters, digits and _, in parts separated by dots");
  }

  // Loaded already, or being loaded further up.
  if(lua_getfield(&state, lua_upvalueindex(2), text) != LUA_TNIL)
  {
    return 1;
  }
  lua_pop(&state, 1);
  if(lua_getfield(&state, lua_upvalueindex(3), text) != LUA_TNIL)
  {
    const auto message = std::format("module '{}' is required while it is still being loaded", name);
    lua_pushlstring(&state, message.data(), message.size());
    return lua_error(&state);
  }
  lua_pop(&state, 1);

  const auto& files = detail::files_in_box(state, lua_upvalueindex(1));
  if(!files.is_mounted("addon"))
  {
    lua_pushstring(&state, "require has no addon: mount to load modules from");
    return lua_error(&state);
  }
  const auto* found = static_cast<const std::string*>(nullptr);
  auto source = std::string{};
  for(const auto& candidate : candidates)
  {
    auto read = files.read(candidate);
    if(read)
    {
      found = &candidate;
      source = std::move(*read);
      break;
    }
    if(read.error() != script_error::not_found)
    {
      const auto message = std::format("module '{}' could not be read from {}", name, candidate);
      lua_pushlstring(&state, message.data(), message.size());
      return lua_error(&state);
    }
  }
  if(found == nullptr)
  {
    const auto message =
      std::format("module '{}' not found: searched {}, {}", name, candidates.front(), candidates.back());
    lua_pushlstring(&state, message.data(), message.size());
    return lua_error(&state);
  }

  auto prefix_size = std::size_t{0};
  const auto* const prefix = lua_tolstring(&state, lua_upvalueindex(6), &prefix_size);
  const auto chunk_name = std::format("@{}{}", std::string_view{prefix, prefix_size}, *found);
  if(luaL_loadbufferx(&state, source.data(), source.size(), chunk_name.c_str(), "t") != LUA_OK)
  {
    return lua_error(&state);
  }
  lua_pushvalue(&state, lua_upvalueindex(4));
  lua_setupvalue(&state, -2, 1);

  // Marked as being loaded while it runs, in protected mode, so that the mark
  // comes off again however the module ends; then its error is raised again.
  lua_pushboolean(&state, 1);
  lua_setfield(&state, lua_upvalueindex(3), text);
  lua_pushvalue(&state, 1);
  lua_pushvalue(&state, lua_upvalueindex(5));
  const auto status = lua_pcall(&state, 2, 1, 0);
  lua_pushnil(&state);
  lua_setfield(&state, lua_upvalueindex(3), text);
  if(status != LUA_OK)
  {
    return lua_error(&state);
  }
  if(lua_isnil(&state, -1))
  {
    lua_pop(&state, 1);
    lua_pushboolean(&state, 1);
  }
  lua_pushvalue(&state, -1);
  lua_setfield(&state, lua_upvalueindex(2), text);
  return 1;
}

///
///
auto context::impl_t::push_require(
  lua_State& state, std::shared_ptr<vfs> files, const int environment, const int second, const std::string_view prefix)
  -> void
{
  const auto environment_index = lua_absindex(&state, environment);
  const auto second_index = lua_absindex(&state, second);
  detail::push_files_box(state, std::move(files));
  lua_createtable(&state, 0, 0);
  lua_createtable(&state, 0, 0);
  lua_pushvalue(&state, environment_index);
  lua_pushvalue(&state, second_index);
  lua_pushlstring(&state, prefix.data(), prefix.size());
  lua_pushcclosure(&state, &detail::guarded<&require_module>, 6);
}

///
///
auto context::impl_t::load_text_only(lua_State* const state) -> int
{
  // load(chunk, chunkname, mode, env). Lua treats an env given as nil as given,
  // and so does this.
  const auto environment_given = lua_gettop(state) >= 4;
  lua_settop(state, 4);
  lua_pushstring(state, "t");
  lua_replace(state, 3);
  if(!environment_given)
  {
    lua_pushvalue(state, lua_upvalueindex(2));
    lua_replace(state, 4);
  }
  lua_pushvalue(state, lua_upvalueindex(1));
  lua_insert(state, 1);
  lua_call(state, 4, LUA_MULTRET);
  return lua_gettop(state);
}

///
///
auto context::impl_t::load_status(const std::string_view code, const std::string_view chunk_name) -> int
{
  auto* const state = state_.get();
  const auto name = std::string{"="}.append(chunk_name);
  const auto status = luaL_loadbufferx(state, code.data(), code.size(), name.c_str(), "t");
  if(status == LUA_OK)
  {
    // A main chunk's first upvalue is always its _ENV.
    push_environment();
    lua_setupvalue(state, -2, 1);
  }
  return status;
}

} // namespace arude::script
