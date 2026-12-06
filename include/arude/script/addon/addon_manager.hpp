///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Running addons: addon_manager, which loads, ticks and unloads them,
/// addon_manager_options, where they keep what they store and what they may
/// do, addon_grant_t, the hook granting permissions, addon_state, where each
/// is in its life, addon_contributions, what each offers the application,
/// and addon_manager_sigs, what the manager announces.
///
#pragma once

#include "arude/pimpl_owner.hpp"
#include "arude/script/addon/addon_locations.hpp"
#include "arude/script/addon/addon_manifest.hpp"
#include "arude/sigslot/sig.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <source_location>
#include <string>
#include <string_view>
#include <vector>

namespace arude::script
{

// Only taken by reference here; the full type is in arude/script/context.hpp.
class context;

} // namespace arude::script

namespace arude::script
{

///
/// Where an addon is in its life.
///
enum class addon_state : std::uint8_t
{
  discovered,  ///< Found, and not yet put in load order.
  resolved,    ///< In load order, and not loaded: loaded on demand, or not yet.
  initialised, ///< Loaded, and its init() has returned.
  shut_down,   ///< Unloaded; it may be loaded again.
  failed       ///< Unable to load, or failed while it ran; failure() says why.
};

///
/// Says whether an addon that is not trusted may have one permission its
/// manifest asks for, such as "vfs.data". An application asks the user, or
/// looks up what the user said before. Asked once for each permission, the
/// first time the addon loads.
///
using addon_grant_t = std::function<bool(const discovered_addon& addon, std::string_view permission)>;

///
/// Where an addon_manager keeps what addons store, and what they may do.
///
struct addon_manager_options final
{
  ///
  /// The quota of a data: or cache: mount unless one is given: 64 MiB.
  ///
  static constexpr auto default_quota = std::uint64_t{64} << 20U;

  ///
  /// The folder each addon's saved variables are kept in, in a file named
  /// after its id, with the extension .toml. Empty keeps them only while
  /// the manager lives, across reloads.
  ///
  std::filesystem::path saved_variables;

  ///
  /// The folder each addon's settings are kept in, in a file named after
  /// its id, with the extension .toml. Empty keeps them only while the
  /// manager lives.
  ///
  std::filesystem::path settings;

  ///
  /// The folder holding each addon's data: mount, a folder named after its
  /// id, made when first written to. Empty gives no addon a data: mount.
  ///
  std::filesystem::path data;

  ///
  /// The folder holding each addon's cache: mount, as data does. What is in
  /// it is the application's to clear at any time.
  ///
  std::filesystem::path cache;

  ///
  /// How many bytes each addon's data: mount may hold.
  ///
  std::uint64_t data_quota = default_quota;

  ///
  /// How many bytes each addon's cache: mount may hold.
  ///
  std::uint64_t cache_quota = default_quota;

  ///
  /// The slots the application has, which addons' menu entries and panels
  /// name; empty takes any.
  ///
  std::vector<std::string> slots;

  ///
  /// Asked about each permission an addon that is not trusted asks for;
  /// empty grants none. A trusted addon has every permission it asks for.
  ///
  addon_grant_t grant;
};

///
/// What one addon offers the application, as its manifest declares it.
///
struct addon_contributions final
{
  std::string addon;                         ///< Its id.
  std::vector<addon_command> commands;       ///< Run through addon_manager::invoke().
  std::vector<addon_menu_entry> menus;       ///< Menu and control-bar entries.
  std::vector<addon_keybinding> keybindings; ///< Keys bound to commands.
  std::vector<addon_setting> settings;       ///< Its settings.
  std::vector<addon_panel> panels;           ///< QML it places.
};

///
/// What an addon_manager announces, through addon_manager::sigs(). Each is
/// emitted on the context's thread, from within the manager's own calls; a
/// slot must not call the manager back.
///
struct addon_manager_sigs final
{
  ///
  /// An addon moved to another state. Called with its id and the state.
  ///
  sigslot::sig<void(std::string, addon_state)> state_changed;
};

///
/// Loads addons into a context, in load order, and runs them: their entry
/// file, init(), tick() and shutdown(), as docs/script-plan.md describes.
///
/// Each addon gets an environment of its own that reads through to what
/// every script shares, with:
///
/// - addon, its handle: id, name, version, and tick_rate();
/// - require, loading modules from its own files and handing each its name
///   and ns, the table its files share;
/// - load, running chunks in that environment unless given another;
/// - arude, which reads through to the shared one, except that its vfs
///   reaches the addon's own mounts; and _G, the environment itself, so the
///   shared arude.vfs, with every mount the host made, is out of reach.
///
/// An addon's mounts are addon:, its own files, read-only; data: and
/// cache:, each a folder of its own under the folders the options name,
/// held to a quota, with the permissions vfs.data and vfs.cache; and each
/// mount of the context's own vfs, as the host made it, with the permission
/// vfs. followed by the mount's name, as in vfs.music. A permission is
/// granted if the addon is trusted, or if the grant hook says so.
///
/// Its entry file runs with its id and ns, and returns its module. What the
/// addon registers while its code runs, connections, hooks, tasks and timers,
/// is released when it is unloaded, whether or not its shutdown() saw to it.
///
/// Its settings, as the user set them, are in addon.settings, and change
/// through setting(), which emits addon.sigs.settings_changed.
///
/// The globals its manifest lists as saved_variables are set before its
/// entry file runs, and read back after shutdown() returns, as data: what
/// cannot be saved, such as a function, is left out and logged. They are
/// not saved for an addon whose init() did not finish.
///
/// Addons tick from run_due(), each at its own rate. One whose tick fails
/// tick_failure_limit times in a row is shut down and marked failed.
///
/// A context has one manager at most, used from the context's thread. The
/// manager must not outlive the context; destroying it unloads every addon,
/// in reverse load order.
///
// NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): the copy members come deleted from arude::noncopyable.
class addon_manager final : private pimpl_owner<addon_manager>
{
public: // Typedefs
  ///
  /// The implementation, defined in src/script; incomplete everywhere else.
  ///
  class impl_t;

public: // Constants
  ///
  /// The tick rate of an addon that does not choose one, in Hz.
  ///
  static constexpr auto default_tick_rate = 60.0;

  ///
  /// How many ticks in a row may fail before the addon is shut down.
  ///
  static constexpr auto tick_failure_limit = std::size_t{10};

public: // Structors / Operators
  ///
  /// Makes a manager with no addons.
  /// \param lua The context to load addons into.
  /// \param options Where saved variables are kept.
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t script_error::in_use if the context has a manager
  ///         already.
  ///
  explicit addon_manager(
    context& lua, addon_manager_options options = {}, std::source_location loc = std::source_location::current());

  ///
  /// Unloads every addon, in reverse load order.
  ///
  ~addon_manager();

  ///
  /// Takes over other's addons; other may then only be destroyed or assigned
  /// to.
  /// \param other The manager to move from.
  ///
  addon_manager(addon_manager&& other) noexcept;

  ///
  /// Unloads this manager's addons and takes over other's.
  /// \param other The manager to move from.
  /// \return This manager.
  ///
  auto operator=(addon_manager&& other) noexcept -> addon_manager&;

public: // Accessors
  ///
  /// \return What the manager announces.
  ///
  [[nodiscard]] auto sigs() -> addon_manager_sigs&;

  ///
  /// \return The addons in load order, followed by those that cannot be
  ///         loaded, by id.
  ///
  [[nodiscard]] auto ids() const -> std::vector<std::string>;

  ///
  /// \param id An addon.
  /// \return Where it is in its life, or nothing if the manager has no such
  ///         addon.
  ///
  [[nodiscard]] auto state(std::string_view id) const -> std::optional<addon_state>;

  ///
  /// \param id An addon.
  /// \return Why it failed, with the traceback if its code raised an error;
  ///         empty unless it is in addon_state::failed.
  ///
  [[nodiscard]] auto failure(std::string_view id) const -> std::string;

  ///
  /// \param id An addon.
  /// \param loc The caller, reported by an exception.
  /// \return Its tick rate in Hz, which it may change at any time.
  /// \throws exception_t script_error::not_found if the manager has no such
  ///         addon.
  ///
  [[nodiscard]] auto tick_rate(std::string_view id, std::source_location loc = std::source_location::current()) const
    -> double;

  ///
  /// \param id An addon.
  /// \return The permissions it was granted, of those its manifest asks for;
  ///         empty until it first loads, or if the manager has no such addon.
  ///
  [[nodiscard]] auto permissions(std::string_view id) const -> std::vector<std::string>;

  ///
  /// Returns what the addons offer the application: those of each addon that
  /// is resolved or initialised, in load order. An addon loaded on demand
  /// offers them before it is loaded, so its menus and keys are there to
  /// load it. Read again when sigs().state_changed says an addon changed.
  /// \return The contributions.
  ///
  [[nodiscard]] auto contributions() const -> std::vector<addon_contributions>;

  ///
  /// \param id An addon.
  /// \param key One of its settings.
  /// \param loc The caller, reported by an exception.
  /// \return The setting's value: as last set, as stored, or its default.
  /// \throws exception_t script_error::not_found if the manager has no such
  ///         addon, or the addon no such setting.
  ///
  [[nodiscard]] auto
  setting(std::string_view id, std::string_view key, std::source_location loc = std::source_location::current()) const
    -> addon_setting_value_t;

public: // Methods
  ///
  /// Takes addons as discover_addons() found them, puts them in load order,
  /// as resolve_addons() does, and loads each that is not loaded on demand.
  /// An addon is marked failed, with what depends on it, if it cannot be put
  /// in order, if a menu entry or panel names a slot the options do not
  /// list, or if a menu entry or keybinding names a command neither it nor
  /// one of its dependencies declares. May be called once.
  /// \param addons The addons, with distinct ids.
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t script_error::in_use if called before.
  ///
  auto start(std::vector<discovered_addon> addons, std::source_location loc = std::source_location::current()) -> void;

  ///
  /// Loads an addon that is not loaded: one loaded on demand, shut down, or
  /// failed while it ran. What it depends on is loaded first. An addon that
  /// fails to load is marked failed, and is not thrown about; what the grant
  /// hook throws is.
  /// \param id The addon.
  /// \param loc The caller, reported by an exception.
  /// \return Whether it is initialised now.
  /// \throws exception_t script_error::not_found if the manager has no such
  ///         addon.
  ///
  auto load(std::string_view id, std::source_location loc = std::source_location::current()) -> bool;

  ///
  /// Unloads an addon, and first what depends on it: shutdown() is called,
  /// then what it registered is released. Unloading one that is not loaded
  /// does nothing.
  /// \param id The addon.
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t script_error::not_found if the manager has no such
  ///         addon.
  ///
  auto unload(std::string_view id, std::source_location loc = std::source_location::current()) -> void;

  ///
  /// Unloads an addon and what depends on it, then loads them again from
  /// their files, which may have changed. The manifest is not read again.
  /// \param id The addon.
  /// \param loc The caller, reported by an exception.
  /// \return Whether it is initialised now.
  /// \throws exception_t script_error::not_found if the manager has no such
  ///         addon.
  ///
  auto reload(std::string_view id, std::source_location loc = std::source_location::current()) -> bool;

  ///
  /// Unloads every addon, in reverse load order.
  ///
  auto stop() -> void;

  ///
  /// Runs a command, as the addon declaring it, which implements it with
  /// arude.commands.implement(). An addon that is resolved and not loaded,
  /// as one loaded on demand is, is loaded first. What the command raises is
  /// reported, as the context reports failures it isolates.
  /// \param command The command's id.
  /// \param loc The caller, reported by an exception.
  /// \return Whether it ran and returned; false if its addon is not
  ///         initialised, failed to load, has not implemented it, or it
  ///         raised an error.
  /// \throws exception_t script_error::not_found if no addon of the
  ///         manager declares the command.
  ///
  auto invoke(std::string_view command, std::source_location loc = std::source_location::current()) -> bool;

  ///
  /// Changes a setting, as the user does on its page, and stores it. A loaded
  /// addon sees the value in addon.settings at once, and its
  /// addon.sigs.settings_changed is emitted with the key and the value; what
  /// a callback raises is reported. An integer is taken for a number setting.
  /// \param id An addon.
  /// \param key One of its settings.
  /// \param value The value.
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t script_error::not_found if the manager has no such
  ///         addon, or the addon no such setting; script_error::invalid_value
  ///         if the value is not of the setting's type or lies outside its
  ///         range.
  ///
  auto setting(
    std::string_view id,
    std::string_view key,
    const addon_setting_value_t& value,
    std::source_location loc = std::source_location::current()) -> void;

  ///
  /// Runs the tick of every addon that is due at or before now, in load order
  /// among those due together. Each runs under the time limit of its own and
  /// is given the seconds since its previous tick; one that fell behind ticks
  /// once, not once for each tick it missed.
  /// \param now The time, on the clock context_options::clock gives.
  /// \return How many ticks ran.
  ///
  auto run_due(std::chrono::steady_clock::time_point now) -> std::size_t;

  ///
  /// \return When the next tick is due, or nothing if no loaded addon has a
  ///         tick.
  ///
  [[nodiscard]] auto next_due() const -> std::optional<std::chrono::steady_clock::time_point>;
};

} // namespace arude::script
