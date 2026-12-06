///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "arude/script/addon/addon_manager.hpp"

#include "arude/exception_report.hpp"
#include "arude/pimpl_owner.hpp"
#include "arude/script/addon/addon_locations.hpp"
#include "arude/script/addon/addon_manifest.hpp"
#include "arude/script/addon/addon_resolution.hpp"
#include "arude/script/addon/addon_version.hpp"
#include "arude/script/context.hpp"
#include "arude/script/detail/binding.hpp"
#include "arude/script/folder_backend.hpp"
#include "arude/script/quota_backend.hpp"
#include "arude/script/script_error.hpp"
#include "arude/script/vfs.hpp"
#include "arude/script/vfs_backend.hpp"
#include "script/addon/addon_settings.hpp"
#include "script/addon/saved_variables.hpp"
#include "script/detail/context_impl.hpp"
#include "script/detail/guarded.hpp"
#include "script/lib/base_library.hpp"

#include <lauxlib.h>
#include <lua.h>
#include <rfl/Generic.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace arude::script
{

namespace
{

///
/// An addon, and how it is doing.
///
struct addon_record final
{
  discovered_addon addon;                              ///< As discovered.
  addon_state state = addon_state::discovered;         ///< Where it is in its life.
  std::string failure;                                 ///< Why it failed, if it did.
  bool resolvable = true;                              ///< Whether its requirements are met.
  bool ticks = false;                                  ///< Whether it is loaded and has a tick.
  double tick_rate = addon_manager::default_tick_rate; ///< In Hz.
  std::chrono::steady_clock::time_point last_tick;     ///< When it last ticked, or was initialised.
  std::chrono::steady_clock::time_point next_due;      ///< When it ticks next.
  std::size_t failures_in_row = 0;                     ///< Ticks failed since the last that did not.
  std::optional<rfl::Generic::Object> saved;           ///< Its saved variables, once read.
  std::optional<std::vector<std::string>> granted;     ///< Its permissions, once asked for.
  detail::setting_values_t settings;                   ///< Its settings, by key.
};

///
/// \param hz A rate.
/// \return Its period.
///
auto period_of(const double hz) -> std::chrono::steady_clock::duration
{
  return std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>{1.0 / hz});
}

///
/// Pushes one of the functions addons.lua hands the manager.
/// \param state The state.
/// \param name The function's name.
///
auto push_addon_function(lua_State& state, const char* const name) -> void
{
  detail::push_internal_table(state);
  lua_getfield(&state, -1, "addons");
  lua_getfield(&state, -1, name);
  lua_replace(&state, -3);
  lua_pop(&state, 1);
}

///
/// Pushes a string.
/// \param state The state.
/// \param text The string.
///
auto push_text(lua_State& state, const std::string_view text) -> void
{
  lua_pushlstring(&state, text.data(), text.size());
}

///
/// Reads what one of addons.lua's functions returned: true, or false and why.
/// \param state The state.
/// \param ok Where the first result is.
/// \return Why it failed; empty if it did not.
///
auto failure_at(lua_State& state, const int ok) -> std::string
{
  if(lua_toboolean(&state, ok) != 0)
  {
    return {};
  }
  auto size = std::size_t{0};
  const auto* const text = luaL_tolstring(&state, ok + 1, &size);
  auto failure = std::string{text, size};
  lua_pop(&state, 1);
  return failure;
}

} // namespace

///
/// The manager's records, and the calls into addons.lua.
///
class addon_manager::impl_t final
{
public: // Structors / Operators
  ///
  /// Ctor; registers the manager with the context.
  /// \param lua The context.
  /// \param options Where saved variables are kept.
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t script_error::in_use if it has a manager already.
  ///
  impl_t(context& lua, addon_manager_options options, std::source_location loc);

  ///
  /// Unloads every addon, and unregisters the manager.
  ///
  ~impl_t();

  impl_t(const impl_t&) = delete;
  impl_t(impl_t&&) = delete;
  auto operator=(const impl_t&) -> impl_t& = delete;
  auto operator=(impl_t&&) -> impl_t& = delete;

public: // Accessors
  ///
  /// \return What the manager announces.
  ///
  [[nodiscard]] auto sigs() -> addon_manager_sigs&;

  ///
  /// \return The ids, in the order of the records.
  ///
  [[nodiscard]] auto ids() const -> std::vector<std::string>;

  ///
  /// \param id An addon.
  /// \return Its record, or nullptr.
  ///
  [[nodiscard]] auto find(std::string_view id) -> addon_record*;

  ///
  /// \param id An addon.
  /// \return Its record, or nullptr.
  ///
  [[nodiscard]] auto find(std::string_view id) const -> const addon_record*;

  ///
  /// \param id An addon.
  /// \param loc The caller, reported by an exception.
  /// \return Its record.
  /// \throws exception_t script_error::not_found if there is none.
  ///
  [[nodiscard]] auto get(std::string_view id, std::source_location loc) -> addon_record&;

public: // Methods
  ///
  /// See addon_manager::start().
  ///
  auto start(std::vector<discovered_addon> addons, std::source_location loc) -> void;

  ///
  /// Loads an addon and what it depends on that is not loaded.
  /// \param record The addon.
  /// \return Whether it is initialised now.
  ///
  auto load(addon_record& record) -> bool;

  ///
  /// Unloads an addon and what depends on it.
  /// \param record The addon.
  ///
  auto unload(addon_record& record) -> void;

  ///
  /// See addon_manager::reload().
  ///
  auto reload(addon_record& record) -> bool;

  ///
  /// See addon_manager::stop().
  ///
  auto stop() -> void;

  ///
  /// See addon_manager::invoke().
  ///
  auto invoke(std::string_view command, std::source_location loc) -> bool;

  ///
  /// See addon_manager::contributions().
  ///
  [[nodiscard]] auto contributions() const -> std::vector<addon_contributions>;

  ///
  /// See addon_manager::setting().
  ///
  [[nodiscard]] auto setting(std::string_view id, std::string_view key, std::source_location loc) const
    -> const addon_setting_value_t&;

  ///
  /// See addon_manager::setting().
  ///
  auto setting(std::string_view id, std::string_view key, const addon_setting_value_t& value, std::source_location loc)
    -> void;

  ///
  /// See addon_manager::run_due().
  ///
  auto run_due(std::chrono::steady_clock::time_point now) -> std::size_t;

  ///
  /// See addon_manager::next_due().
  ///
  [[nodiscard]] auto next_due() const -> std::optional<std::chrono::steady_clock::time_point>;

private: // Lua callbacks
  ///
  /// internal.addon_tick_rate(id, hz): sets an addon's rate if hz is given,
  /// which addons.lua has checked, and returns it. Its upvalue is the
  /// impl_t, as light userdata.
  ///
  static auto tick_rate_function(lua_State& state) -> int;

private: // Methods
  ///
  /// Calls into Lua in protected mode, under the time limit of its own.
  /// \param body What to do, given the state and where to put a failure.
  /// \return The failure: what the body put there, the error that escaped
  ///         it, or that it ran too long. Empty if there was none.
  ///
  auto call_lua(const std::function<void(lua_State&, std::string&)>& body) -> std::string;

  ///
  /// Loads one addon whose dependencies are initialised.
  /// \param record The addon.
  /// \return Whether it is initialised now.
  ///
  auto load_one(addon_record& record) -> bool;

  ///
  /// \param record An addon.
  /// \return The permissions it asks for that it is granted.
  ///
  [[nodiscard]] auto grant(const addon_record& record) const -> std::vector<std::string>;

  ///
  /// \param record An addon, with its permissions granted.
  /// \return The files it reaches: its own, and the mounts it was granted.
  ///
  [[nodiscard]] auto files_of(const addon_record& record) const -> std::shared_ptr<vfs>;

  ///
  /// Shuts one initialised addon down and releases what it registered.
  /// \param record The addon.
  /// \param state shut_down or failed.
  /// \param failure Why it failed, for failed.
  ///
  auto shut_down(addon_record& record, addon_state state, std::string failure) -> void;

  ///
  /// Reads an addon's saved variables from its file, if there is a folder
  /// for them; a file that cannot be read is logged, and read as empty.
  /// \param record The addon.
  /// \return The values.
  ///
  [[nodiscard]] auto read_saved(const addon_record& record) -> rfl::Generic::Object;

  ///
  /// Reads an addon's settings from its file, if there is a folder for them,
  /// taking the default of each that has no value there, or one that does
  /// not fit; what does not fit, or a file that cannot be read, is logged.
  /// \param record The addon.
  ///
  auto read_settings(addon_record& record) -> void;

  ///
  /// Stores an addon's settings in its file, if there is a folder for them;
  /// a failure is logged.
  /// \param record The addon.
  ///
  auto store_settings(const addon_record& record) -> void;

  ///
  /// \param record An addon in load order.
  /// \return What is wrong with its contributions, as start() checks them;
  ///         empty if nothing is.
  ///
  [[nodiscard]] auto contribution_problem(const addon_record& record) const -> std::string;

  ///
  /// Reads an addon's saved variables out of its environment and keeps
  /// them, in its file too if there is a folder for them. What cannot be
  /// saved or written is logged.
  /// \param record The addon.
  ///
  auto save(addon_record& record) -> void;

  ///
  /// Shuts an addon that keeps failing down, and what depends on it, and
  /// marks them failed.
  /// \param record The addon.
  /// \param failure Why.
  ///
  auto fail(addon_record& record, std::string failure) -> void;

  ///
  /// Loads addons in load order, each whose dependencies are initialised by
  /// then; the others fail.
  /// \param records The addons.
  ///
  auto load_in_order(const std::set<const addon_record*>& records) -> void;

  ///
  /// \param record An addon.
  /// \return It and every addon depending on it, directly or not, in load
  ///         order.
  ///
  [[nodiscard]] auto with_dependents(const addon_record& record) -> std::vector<addon_record*>;

  ///
  /// Moves an addon to a state, and announces it.
  /// \param record The addon.
  /// \param state The state.
  /// \param failure Why it failed, for failed.
  ///
  auto change(addon_record& record, addon_state state, std::string failure = {}) -> void;

  ///
  /// \return The time on the context's clock.
  ///
  [[nodiscard]] auto now() const -> std::chrono::steady_clock::time_point;

  context& lua_;
  addon_manager_options options_;
  addon_manager_sigs sigs_;
  std::vector<addon_record> records_;
  bool started_ = false;
};

///
///
addon_manager::impl_t::impl_t(context& lua, addon_manager_options options, const std::source_location loc)
  : lua_{lua}
  , options_{std::move(options)}
{
  auto taken = false;
  detail::protect(
    lua_.state(),
    [this, &taken](lua_State& state) -> void
    {
      detail::push_internal_table(state);
      taken = lua_getfield(&state, -1, "addon_tick_rate") != LUA_TNIL;
      lua_pop(&state, 1);
      if(!taken)
      {
        lua_pushlightuserdata(&state, this);
        lua_pushcclosure(&state, &detail::guarded<&tick_rate_function>, 1);
        lua_setfield(&state, -2, "addon_tick_rate");
      }
      lua_pop(&state, 1);
    },
    loc);
  if(taken)
  {
    throw exception_t{"the context has an addon manager already", script_error::in_use, loc};
  }
}

///
///
addon_manager::impl_t::~impl_t()
{
  try
  {
    stop();
    detail::protect(
      lua_.state(),
      [](lua_State& state) -> void
      {
        detail::push_internal_table(state);
        lua_pushnil(&state);
        lua_setfield(&state, -2, "addon_tick_rate");
        lua_pop(&state, 1);
      },
      std::source_location::current());
  }
  catch(...)
  {
    detail::log_failure("Destroying an addon manager");
  }
}

///
///
auto addon_manager::impl_t::sigs() -> addon_manager_sigs&
{
  return sigs_;
}

///
///
auto addon_manager::impl_t::ids() const -> std::vector<std::string>
{
  auto ids = std::vector<std::string>{};
  ids.reserve(records_.size());
  for(const auto& record : records_)
  {
    ids.push_back(record.addon.manifest.id);
  }
  return ids;
}

///
///
auto addon_manager::impl_t::find(const std::string_view id) -> addon_record*
{
  const auto found = std::ranges::find(
    records_, id, [](const addon_record& record) -> const std::string& { return record.addon.manifest.id; });
  return found == records_.end() ? nullptr : &*found;
}

///
///
auto addon_manager::impl_t::find(const std::string_view id) const -> const addon_record*
{
  const auto found = std::ranges::find(
    records_, id, [](const addon_record& record) -> const std::string& { return record.addon.manifest.id; });
  return found == records_.end() ? nullptr : &*found;
}

///
///
auto addon_manager::impl_t::get(const std::string_view id, const std::source_location loc) -> addon_record&
{
  auto* const record = find(id);
  if(record == nullptr)
  {
    throw exception_t{std::format("there is no addon '{}'", id), script_error::not_found, loc};
  }
  return *record;
}

///
///
auto addon_manager::impl_t::start(std::vector<discovered_addon> addons, const std::source_location loc) -> void
{
  if(started_)
  {
    throw exception_t{"the addon manager has been started already", script_error::in_use, loc};
  }
  started_ = true;
  auto manifests = std::vector<std::reference_wrapper<const addon_manifest>>{};
  for(const auto& addon : addons)
  {
    manifests.emplace_back(addon.manifest);
  }
  const auto resolution = resolve_addons(manifests);
  auto by_id = std::map<std::string, discovered_addon, std::less<>>{};
  for(auto& addon : addons)
  {
    auto id = addon.manifest.id;
    by_id.emplace(std::move(id), std::move(addon));
  }
  records_.reserve(by_id.size());
  for(const auto& id : resolution.order)
  {
    records_.push_back(addon_record{.addon = std::move(by_id.at(id))});
  }
  for(const auto& failure : resolution.failures)
  {
    records_.push_back(addon_record{.addon = std::move(by_id.at(failure.id)), .resolvable = false});
  }

  // In load order, so what an addon depends on has been looked at first.
  auto unusable = std::set<std::string, std::less<>>{};
  for(auto& record : records_)
  {
    read_settings(record);
    const auto& manifest = record.addon.manifest;
    auto problem = std::string{};
    if(!record.resolvable)
    {
      problem = std::ranges::find(resolution.failures, manifest.id, &addon_failure::id)->message;
    }
    else if(const auto failed = std::ranges::find_if(
              manifest.dependencies,
              [&unusable](const addon_requirement& dependency) -> bool { return unusable.contains(dependency.id); });
            failed != manifest.dependencies.end())
    {
      problem = std::format("it needs {}, which failed", failed->id);
    }
    else
    {
      problem = contribution_problem(record);
    }
    if(problem.empty())
    {
      change(record, addon_state::resolved);
      continue;
    }
    record.resolvable = false;
    unusable.insert(manifest.id);
    change(record, addon_state::failed, std::move(problem));
  }
  for(auto& record : records_)
  {
    if(record.state == addon_state::resolved && !record.addon.manifest.load_on_demand)
    {
      std::ignore = load(record);
    }
  }
}

///
///
auto addon_manager::impl_t::load(addon_record& record) -> bool
{
  if(record.state == addon_state::initialised)
  {
    return true;
  }
  if(!record.resolvable)
  {
    return false;
  }
  // It and what it depends on, directly or not, that waits to be loaded. A
  // dependency that failed is not tried again; it fails this one instead.
  auto needed = std::set<const addon_record*>{&record};
  auto pending = std::vector<const addon_record*>{&record};
  while(!pending.empty())
  {
    const auto* const next = pending.back();
    pending.pop_back();
    for(const auto& dependency : next->addon.manifest.dependencies)
    {
      const auto* const required = find(dependency.id);
      const auto waiting = required->state == addon_state::resolved || required->state == addon_state::shut_down;
      if(waiting && needed.insert(required).second)
      {
        pending.push_back(required);
      }
    }
  }
  load_in_order(needed);
  return record.state == addon_state::initialised;
}

///
///
auto addon_manager::impl_t::unload(addon_record& record) -> void
{
  for(auto* const affected : with_dependents(record) | std::views::reverse)
  {
    if(affected->state == addon_state::initialised)
    {
      shut_down(*affected, addon_state::shut_down, {});
    }
  }
}

///
///
auto addon_manager::impl_t::reload(addon_record& record) -> bool
{
  auto again = std::set<const addon_record*>{&record};
  for(const auto* const affected : with_dependents(record))
  {
    if(affected->state == addon_state::initialised)
    {
      again.insert(affected);
    }
  }
  unload(record);
  if(!record.resolvable)
  {
    return false;
  }
  load_in_order(again);
  return record.state == addon_state::initialised;
}

///
///
auto addon_manager::impl_t::stop() -> void
{
  for(auto& record : records_ | std::views::reverse)
  {
    if(record.state == addon_state::initialised)
    {
      shut_down(record, addon_state::shut_down, {});
    }
  }
}

///
///
auto addon_manager::impl_t::run_due(const std::chrono::steady_clock::time_point now) -> std::size_t
{
  // Those due now, in load order. One that a tick unloads is passed over.
  auto due = std::vector<addon_record*>{};
  for(auto& record : records_)
  {
    if(record.ticks && record.next_due <= now)
    {
      due.push_back(&record);
    }
  }
  auto ran = std::size_t{0};
  for(auto* const record : due)
  {
    if(!record->ticks)
    {
      continue;
    }
    const auto dt = std::chrono::duration<double>{now - record->last_tick}.count();
    // Set before the tick runs, so a rate it sets is not overwritten.
    // Fallen behind, an addon ticks once and goes on from now.
    const auto period = period_of(record->tick_rate);
    record->last_tick = now;
    record->next_due += period;
    if(record->next_due <= now)
    {
      record->next_due = now + period;
    }
    const auto& id = record->addon.manifest.id;
    const auto failure = call_lua(
      [&id, dt](lua_State& state, std::string& problem) -> void
      {
        push_addon_function(state, "tick");
        push_text(state, id);
        lua_pushnumber(&state, dt);
        lua_call(&state, 2, 2);
        problem = failure_at(state, -2);
        lua_pop(&state, 2);
      });
    ++ran;
    if(failure.empty())
    {
      record->failures_in_row = 0;
      continue;
    }
    context::impl_t::owner_of(lua_.state()).report_failure(std::format("The tick of addon {}", id), failure);
    if(++record->failures_in_row >= tick_failure_limit)
    {
      fail(
        *record, std::format("its tick failed {} times in a row, the last time with: {}", tick_failure_limit, failure));
    }
  }
  return ran;
}

///
///
auto addon_manager::impl_t::invoke(const std::string_view command, const std::source_location loc) -> bool
{
  const auto declares = [command](const addon_record& candidate) -> bool
  { return std::ranges::contains(candidate.addon.manifest.commands, command, &addon_command::id); };
  const auto found = std::ranges::find_if(records_, declares);
  if(found == records_.end())
  {
    throw exception_t{std::format("no addon declares command '{}'", command), script_error::not_found, loc};
  }
  auto& record = *found;
  if(record.state == addon_state::resolved && !load(record))
  {
    return false;
  }
  if(record.state != addon_state::initialised)
  {
    return false;
  }
  const auto failure = call_lua(
    [command](lua_State& state, std::string& problem) -> void
    {
      detail::push_internal_table(state);
      lua_getfield(&state, -1, "commands");
      lua_getfield(&state, -1, "run");
      push_text(state, command);
      lua_call(&state, 1, 2);
      problem = failure_at(state, -2);
      lua_pop(&state, 4);
    });
  if(!failure.empty())
  {
    context::impl_t::owner_of(lua_.state()).report_failure(std::format("Command {}", command), failure);
    return false;
  }
  return true;
}

///
///
auto addon_manager::impl_t::contributions() const -> std::vector<addon_contributions>
{
  auto offered = std::vector<addon_contributions>{};
  for(const auto& record : records_)
  {
    if(record.state != addon_state::resolved && record.state != addon_state::initialised)
    {
      continue;
    }
    const auto& manifest = record.addon.manifest;
    offered.push_back(
      addon_contributions{
        .addon = manifest.id,
        .commands = manifest.commands,
        .menus = manifest.menus,
        .keybindings = manifest.keybindings,
        .settings = manifest.settings,
        .panels = manifest.panels,
      });
  }
  return offered;
}

///
///
auto addon_manager::impl_t::next_due() const -> std::optional<std::chrono::steady_clock::time_point>
{
  auto due = std::optional<std::chrono::steady_clock::time_point>{};
  for(const auto& record : records_)
  {
    if(record.ticks && (!due || record.next_due < *due))
    {
      due = record.next_due;
    }
  }
  return due;
}

///
///
auto addon_manager::impl_t::tick_rate_function(lua_State& state) -> int
{
  auto& self = *static_cast<impl_t*>(lua_touserdata(&state, lua_upvalueindex(1)));
  auto size = std::size_t{0};
  const auto* const text = luaL_checklstring(&state, 1, &size);
  auto* const record = self.find(std::string_view{text, size});
  if(record == nullptr)
  {
    push_text(state, std::format("the addon manager has no addon '{}'", std::string_view{text, size}));
    return lua_error(&state);
  }
  if(!lua_isnoneornil(&state, 2))
  {
    record->tick_rate = luaL_checknumber(&state, 2);
    record->next_due = record->last_tick + period_of(record->tick_rate);
  }
  lua_pushnumber(&state, record->tick_rate);
  return 1;
}

///
///
auto addon_manager::impl_t::call_lua(const std::function<void(lua_State&, std::string&)>& body) -> std::string
{
  auto& state = lua_.state();
  auto& core = context::impl_t::owner_of(state);
  auto failure = std::string{};
  core.enter();
  try
  {
    detail::protect(
      state,
      [&body, &failure](lua_State& protected_state) -> void { body(protected_state, failure); },
      std::source_location::current());
  }
  catch(...)
  {
    failure = exception_report();
  }
  if(core.leave())
  {
    failure = "script ran too long";
  }
  return failure;
}

///
///
auto addon_manager::impl_t::load_one(addon_record& record) -> bool
{
  const auto& manifest = record.addon.manifest;
  const auto& id = manifest.id;
  auto source = record.addon.files->read(manifest.main);
  if(!source)
  {
    change(record, addon_state::failed, std::format("its entry file {} could not be read", manifest.main));
    return false;
  }
  if(!record.granted)
  {
    record.granted = grant(record);
  }
  const auto files = files_of(record);
  context::impl_t::owner_of(lua_.state()).owner_files(id, files);
  if(!manifest.saved_variables.empty() && !record.saved)
  {
    record.saved = read_saved(record);
  }
  record.tick_rate = default_tick_rate;
  record.failures_in_row = 0;
  auto has_tick = false;
  auto failure = call_lua(
    [&](lua_State& state, std::string& problem) -> void
    {
      push_addon_function(state, "create");
      push_text(state, id);
      push_text(state, manifest.name);
      push_text(state, to_string(manifest.version));
      detail::push_vfs_functions(state, files);
      lua_createtable(&state, static_cast<int>(manifest.commands.size()), 0);
      auto key = lua_Integer{0};
      for(const auto& command : manifest.commands)
      {
        push_text(state, command.id);
        lua_rawseti(&state, -2, ++key);
      }
      detail::push_settings(state, record.settings);
      lua_call(&state, 6, 2);
      context::impl_t::equip_environment(state, -2, -1, files, id);
      if(record.saved)
      {
        detail::write_saved_variables(state, -2, *record.saved, manifest.saved_variables);
      }
      lua_pop(&state, 2);

      push_addon_function(state, "run_entry");
      push_text(state, id);
      push_text(state, *source);
      push_text(state, manifest.main);
      lua_call(&state, 3, 4);
      problem = failure_at(state, -4);
      has_tick = lua_toboolean(&state, -2) != 0;
      if(lua_isnumber(&state, -1) != 0)
      {
        record.tick_rate = lua_tonumber(&state, -1);
      }
      lua_pop(&state, 4);
    });
  if(failure.empty())
  {
    failure = call_lua(
      [&id](lua_State& state, std::string& problem) -> void
      {
        push_addon_function(state, "init");
        push_text(state, id);
        lua_call(&state, 1, 2);
        problem = failure_at(state, -2);
        lua_pop(&state, 2);
      });
  }
  if(!failure.empty())
  {
    // init() did not finish, so shutdown() is not called; what the addon
    // registered so far is released all the same.
    std::ignore = call_lua(
      [&id](lua_State& state, std::string& /*problem*/) -> void
      {
        push_addon_function(state, "remove");
        push_text(state, id);
        lua_call(&state, 1, 0);
      });
    context::impl_t::owner_of(lua_.state()).owner_files(id, nullptr);
    context::impl_t::owner_of(lua_.state()).report_failure(std::format("Loading addon {}", id), failure);
    change(record, addon_state::failed, std::move(failure));
    return false;
  }
  record.ticks = has_tick;
  record.last_tick = now();
  record.next_due = record.last_tick + period_of(record.tick_rate);
  change(record, addon_state::initialised);
  return true;
}

///
///
auto addon_manager::impl_t::grant(const addon_record& record) const -> std::vector<std::string>
{
  const auto& addon = record.addon;
  auto granted = std::vector<std::string>{};
  for(const auto& permission : addon.manifest.permissions)
  {
    if(addon.trusted || (options_.grant && options_.grant(addon, permission)))
    {
      granted.push_back(permission);
    }
  }
  return granted;
}

///
///
auto addon_manager::impl_t::files_of(const addon_record& record) const -> std::shared_ptr<vfs>
{
  const auto& id = record.addon.manifest.id;
  const auto allowed = [&record](const std::string_view mount) -> bool
  { return std::ranges::contains(*record.granted, std::format("vfs.{}", mount)); };
  const auto writable =
    [&id](const std::filesystem::path& folder, const std::uint64_t quota) -> std::shared_ptr<const vfs_backend>
  {
    return std::make_shared<quota_backend>(
      std::make_shared<folder_backend>(folder / id, folder_access::read_write), quota);
  };

  auto files = std::make_shared<vfs>();
  files->mount("addon", record.addon.files);
  if(!options_.data.empty() && allowed("data"))
  {
    files->mount("data", writable(options_.data, options_.data_quota));
  }
  if(!options_.cache.empty() && allowed("cache"))
  {
    files->mount("cache", writable(options_.cache, options_.cache_quota));
  }
  // The host's own mounts, as it made them; the three above are the addon's,
  // whatever the host has by those names.
  const auto& host = std::as_const(lua_).file_system();
  for(const auto& name : host.mount_names())
  {
    if(name != "addon" && name != "data" && name != "cache" && allowed(name))
    {
      files->mount(name, host.backend(name));
    }
  }
  return files;
}

///
///
auto addon_manager::impl_t::shut_down(addon_record& record, const addon_state state, std::string failure) -> void
{
  const auto& id = record.addon.manifest.id;
  record.ticks = false;
  auto& core = context::impl_t::owner_of(lua_.state());
  const auto problem = call_lua(
    [&id](lua_State& lua_state, std::string& shutdown_problem) -> void
    {
      push_addon_function(lua_state, "shutdown");
      push_text(lua_state, id);
      lua_call(&lua_state, 1, 2);
      shutdown_problem = failure_at(lua_state, -2);
      lua_pop(&lua_state, 2);
    });
  if(!problem.empty())
  {
    core.report_failure(std::format("The shutdown of addon {}", id), problem);
  }
  if(!record.addon.manifest.saved_variables.empty())
  {
    save(record);
  }
  const auto release_problem = call_lua(
    [&id](lua_State& lua_state, std::string& /*problem*/) -> void
    {
      push_addon_function(lua_state, "remove");
      push_text(lua_state, id);
      lua_call(&lua_state, 1, 0);
    });
  if(!release_problem.empty())
  {
    core.report_failure(std::format("Releasing what addon {} registered", id), release_problem);
  }
  core.owner_files(id, nullptr);
  change(record, state, std::move(failure));
}

///
///
auto addon_manager::impl_t::read_saved(const addon_record& record) -> rfl::Generic::Object
{
  if(options_.saved_variables.empty())
  {
    return {};
  }
  try
  {
    return detail::load_saved_variables(options_.saved_variables / std::format("{}.toml", record.addon.manifest.id));
  }
  catch(...)
  {
    context::impl_t::owner_of(lua_.state())
      .report_failure(
        std::format("Reading the saved variables of addon {}", record.addon.manifest.id), exception_report());
    return {};
  }
}

///
///
auto addon_manager::impl_t::save(addon_record& record) -> void
{
  const auto& manifest = record.addon.manifest;
  auto& core = context::impl_t::owner_of(lua_.state());
  const auto where = std::format("Saving the saved variables of addon {}", manifest.id);
  auto saved = detail::saved_values{};
  const auto failure = call_lua(
    [&manifest, &saved](lua_State& state, std::string& /*problem*/) -> void
    {
      push_addon_function(state, "environment");
      push_text(state, manifest.id);
      lua_call(&state, 1, 1);
      saved = detail::read_saved_variables(state, -1, manifest.saved_variables);
      lua_pop(&state, 1);
    });
  if(!failure.empty())
  {
    core.report_failure(where, failure);
    return;
  }
  for(const auto& problem : saved.problems)
  {
    core.report_failure(where, problem);
  }
  record.saved = std::move(saved.values);
  if(options_.saved_variables.empty())
  {
    return;
  }
  try
  {
    detail::store_saved_variables(options_.saved_variables / std::format("{}.toml", manifest.id), *record.saved);
  }
  catch(...)
  {
    core.report_failure(where, exception_report());
  }
}

///
///
auto addon_manager::impl_t::read_settings(addon_record& record) -> void
{
  const auto& manifest = record.addon.manifest;
  auto& core = context::impl_t::owner_of(lua_.state());
  const auto where = std::format("Reading the settings of addon {}", manifest.id);
  auto stored = rfl::Generic::Object{};
  if(!options_.settings.empty() && !manifest.settings.empty())
  {
    try
    {
      // Kept in the same form as saved variables.
      stored = detail::load_saved_variables(options_.settings / std::format("{}.toml", manifest.id));
    }
    catch(...)
    {
      core.report_failure(where, exception_report());
    }
  }
  auto problems = std::vector<std::string>{};
  record.settings = detail::settings_from(manifest.settings, stored, problems);
  for(const auto& problem : problems)
  {
    core.report_failure(where, problem);
  }
}

///
///
auto addon_manager::impl_t::contribution_problem(const addon_record& record) const -> std::string
{
  const auto& manifest = record.addon.manifest;
  const auto known_slot = [this](const std::string& slot) -> bool
  { return options_.slots.empty() || std::ranges::contains(options_.slots, slot); };
  const auto declared_by = [](const addon_manifest& declaring, const std::string& command) -> bool
  { return std::ranges::contains(declaring.commands, command, &addon_command::id); };
  const auto reachable = [this, &manifest, &declared_by](const std::string& command) -> bool
  {
    return declared_by(manifest, command) ||
           std::ranges::any_of(
             manifest.dependencies,
             [this, &declared_by, &command](const addon_requirement& dependency) -> bool
             { return declared_by(find(dependency.id)->addon.manifest, command); });
  };
  for(const auto& menu : manifest.menus)
  {
    if(!known_slot(menu.slot))
    {
      return std::format(
        "its menu entry for {} names slot '{}', which the application does not have", menu.command, menu.slot);
    }
    if(!reachable(menu.command))
    {
      return std::format(
        "its menu entry names command '{}', which neither it nor its dependencies declare", menu.command);
    }
  }
  for(const auto& binding : manifest.keybindings)
  {
    if(!reachable(binding.command))
    {
      return std::format(
        "its keybinding {} names command '{}', which neither it nor its dependencies declare",
        binding.key,
        binding.command);
    }
  }
  for(const auto& panel : manifest.panels)
  {
    if(!known_slot(panel.slot))
    {
      return std::format("its panel {} names slot '{}', which the application does not have", panel.id, panel.slot);
    }
  }
  return {};
}

///
///
auto addon_manager::impl_t::store_settings(const addon_record& record) -> void
{
  if(options_.settings.empty())
  {
    return;
  }
  const auto& id = record.addon.manifest.id;
  try
  {
    detail::store_saved_variables(
      options_.settings / std::format("{}.toml", id), detail::settings_to_object(record.settings));
  }
  catch(...)
  {
    context::impl_t::owner_of(lua_.state())
      .report_failure(std::format("Storing the settings of addon {}", id), exception_report());
  }
}

///
///
auto addon_manager::impl_t::setting(
  const std::string_view id, const std::string_view key, const std::source_location loc) const
  -> const addon_setting_value_t&
{
  const auto* const record = find(id);
  if(record == nullptr)
  {
    throw exception_t{std::format("there is no addon '{}'", id), script_error::not_found, loc};
  }
  const auto found = record->settings.find(key);
  if(found == record->settings.end())
  {
    throw exception_t{std::format("addon '{}' has no setting '{}'", id, key), script_error::not_found, loc};
  }
  return found->second;
}

///
///
auto addon_manager::impl_t::setting(
  const std::string_view id,
  const std::string_view key,
  const addon_setting_value_t& value,
  const std::source_location loc) -> void
{
  auto& record = get(id, loc);
  const auto& declared = record.addon.manifest.settings;
  const auto found = std::ranges::find(declared, key, &addon_setting::key);
  if(found == declared.end())
  {
    throw exception_t{std::format("addon '{}' has no setting '{}'", id, key), script_error::not_found, loc};
  }
  auto fitted = detail::fit_setting_value(*found, detail::setting_to_generic(value));
  if(!fitted)
  {
    throw exception_t{
      std::format("the value is not of the type of setting '{}' of addon '{}', or lies outside its range", key, id),
      script_error::invalid_value,
      loc};
  }
  const auto& stored = record.settings.insert_or_assign(found->key, std::move(*fitted)).first->second;
  store_settings(record);
  if(record.state != addon_state::initialised)
  {
    return;
  }
  const auto failure = call_lua(
    [&record, key, &stored](lua_State& state, std::string& /*problem*/) -> void
    {
      push_addon_function(state, "set_setting");
      push_text(state, record.addon.manifest.id);
      push_text(state, key);
      detail::push_setting_value(state, stored);
      lua_call(&state, 3, 0);
    });
  if(!failure.empty())
  {
    context::impl_t::owner_of(lua_.state())
      .report_failure(std::format("Changing setting {} of addon {}", key, id), failure);
  }
}

///
///
auto addon_manager::impl_t::fail(addon_record& record, std::string failure) -> void
{
  const auto& id = record.addon.manifest.id;
  // The addon itself comes first in load order, so last here.
  for(auto* const affected : with_dependents(record) | std::views::reverse)
  {
    if(affected != &record && affected->state == addon_state::initialised)
    {
      shut_down(*affected, addon_state::failed, std::format("it needs {}, which failed", id));
    }
  }
  shut_down(record, addon_state::failed, std::move(failure));
}

///
///
auto addon_manager::impl_t::load_in_order(const std::set<const addon_record*>& records) -> void
{
  for(auto& record : records_)
  {
    if(!records.contains(&record) || record.state == addon_state::initialised)
    {
      continue;
    }
    const auto& dependencies = record.addon.manifest.dependencies;
    const auto missing = std::ranges::find_if(
      dependencies,
      [this](const addon_requirement& dependency) -> bool
      { return find(dependency.id)->state != addon_state::initialised; });
    if(missing == dependencies.end())
    {
      std::ignore = load_one(record);
    }
    else
    {
      change(record, addon_state::failed, std::format("it needs {}, which failed", missing->id));
    }
  }
}

///
///
auto addon_manager::impl_t::with_dependents(const addon_record& record) -> std::vector<addon_record*>
{
  // Dependents come later in load order, so one pass finds them all.
  auto affected = std::set<std::string_view>{record.addon.manifest.id};
  auto found = std::vector<addon_record*>{};
  for(auto& candidate : records_)
  {
    const auto depends = std::ranges::any_of(
      candidate.addon.manifest.dependencies,
      [&affected](const addon_requirement& dependency) -> bool { return affected.contains(dependency.id); });
    if(&candidate == &record || (candidate.resolvable && depends))
    {
      affected.insert(candidate.addon.manifest.id);
      found.push_back(&candidate);
    }
  }
  return found;
}

///
///
auto addon_manager::impl_t::change(addon_record& record, const addon_state state, std::string failure) -> void
{
  record.state = state;
  record.failure = state == addon_state::failed ? std::move(failure) : std::string{};
  sigs_.state_changed(record.addon.manifest.id, state);
}

///
///
auto addon_manager::impl_t::now() const -> std::chrono::steady_clock::time_point
{
  return detail::clock_now(lua_.state());
}

///
///
addon_manager::addon_manager(context& lua, addon_manager_options options, const std::source_location loc)
  : pimpl_owner{std::make_unique<impl_t>(lua, std::move(options), loc)}
{
}

///
///
addon_manager::~addon_manager() = default;

///
///
addon_manager::addon_manager(addon_manager&& other) noexcept = default;

///
///
auto addon_manager::operator=(addon_manager&& other) noexcept -> addon_manager& = default;

///
///
auto addon_manager::sigs() -> addon_manager_sigs&
{
  return impl().sigs();
}

///
///
auto addon_manager::ids() const -> std::vector<std::string>
{
  return impl().ids();
}

///
///
auto addon_manager::state(const std::string_view id) const -> std::optional<addon_state>
{
  const auto* const record = impl().find(id);
  return record == nullptr ? std::nullopt : std::optional{record->state};
}

///
///
auto addon_manager::failure(const std::string_view id) const -> std::string
{
  const auto* const record = impl().find(id);
  return record == nullptr ? std::string{} : record->failure;
}

///
///
auto addon_manager::tick_rate(const std::string_view id, const std::source_location loc) const -> double
{
  const auto* const record = impl().find(id);
  if(record == nullptr)
  {
    throw exception_t{std::format("there is no addon '{}'", id), script_error::not_found, loc};
  }
  return record->tick_rate;
}

///
///
auto addon_manager::permissions(const std::string_view id) const -> std::vector<std::string>
{
  const auto* const record = impl().find(id);
  return record == nullptr || !record->granted ? std::vector<std::string>{} : *record->granted;
}

///
///
auto addon_manager::contributions() const -> std::vector<addon_contributions>
{
  return impl().contributions();
}

///
///
auto addon_manager::setting(const std::string_view id, const std::string_view key, const std::source_location loc) const
  -> addon_setting_value_t
{
  return impl().setting(id, key, loc);
}

///
///
auto addon_manager::start(std::vector<discovered_addon> addons, const std::source_location loc) -> void
{
  impl().start(std::move(addons), loc);
}

///
///
auto addon_manager::load(const std::string_view id, const std::source_location loc) -> bool
{
  return impl().load(impl().get(id, loc));
}

///
///
auto addon_manager::unload(const std::string_view id, const std::source_location loc) -> void
{
  impl().unload(impl().get(id, loc));
}

///
///
auto addon_manager::reload(const std::string_view id, const std::source_location loc) -> bool
{
  return impl().reload(impl().get(id, loc));
}

///
///
auto addon_manager::stop() -> void
{
  impl().stop();
}

///
///
auto addon_manager::invoke(const std::string_view command, const std::source_location loc) -> bool
{
  return impl().invoke(command, loc);
}

///
///
auto addon_manager::setting(
  const std::string_view id,
  const std::string_view key,
  const addon_setting_value_t& value,
  const std::source_location loc) -> void
{
  impl().setting(id, key, value, loc);
}

///
///
auto addon_manager::run_due(const std::chrono::steady_clock::time_point now) -> std::size_t
{
  return impl().run_due(now);
}

///
///
auto addon_manager::next_due() const -> std::optional<std::chrono::steady_clock::time_point>
{
  return impl().next_due();
}

} // namespace arude::script
