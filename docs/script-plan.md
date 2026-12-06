# Plan: Lua scripting in `arude/script`

Status: design agreed, not yet implemented. No code is written until the
owner confirms.

Scripting support for a QML application that plays video through libmpv. The
goals:

1. **Addons**, the way players extend World of Warcraft, Farming Simulator 25
   or Supreme Commander: Forged Alliance.
2. **Callbacks**: scripts run when an `arude::sigslot::sig` fires.
3. **Debugging** Lua from VS Code.
4. **Later pull request**: remote function calls and live variable watching,
   carried by the owner's own RPC.

Code lives in `include/arude/script/` and `src/script/` under `arude::script`,
tests in `test/script/`, and a sample host in `examples/script/`. Everything
that touches Qt lives in a companion library, **libarudeqt**; libarude stays
free of Qt.

---

## 1. Decisions

| Topic | Decision |
| --- | --- |
| Lua | **5.5.1**, compiled as C++ |
| Binding library | **LuaBridge3**, pinned to a tag (currently `3.0-rc16`) |
| Lua states | **One core state**, on a thread of its own |
| Trust | Addons are untrusted by default; permissions unlock more |
| Manifest | **TOML**, read through `arude::config` |
| UI | QML. Lua never draws. Addons attach through **contribution points**, and trusted addons also get an escape hatch |
| Addon QML | Restricted for every addon; unrestricted for addons granted `qml.trusted` |
| UI slots | Main menu, control bar, playlist item context menu, video overlay, status bar, settings, notifications, dialogs, command palette |
| `when` conditions on contributions | Later |
| Qt-side code | **libarudeqt**, in a repository of its own |
| Addon lifecycle | Optional `init`, `tick` and `shutdown` functions on the addon's module. Each addon sets its tick rate, 1 to 1000 Hz |
| Tick driver | Later pull request: its own timer, or driven externally by the host |
| Signals in Lua | Grouped per module as `module.sigs.<name>`, no `on_` prefix, mirroring C++'s `sigs()` bundles. libarude's conventions drop `on_` for C++ signals too |
| Waiting on Lua callbacks | Follows the signal's return type; `void` signals can be made to wait. **The GUI thread never waits**; it gets answers through queries, asynchronously. Timeout 1000 ms by default |
| Debugging | Standard DAP from VS Code. Registered C++ variables get no special handling; they show up through normal Lua debugging |
| Remote calls and live watching | Later pull request, over the owner's RPC. No JSON-RPC |
| libmpv | The application switches off mpv's own Lua script loading |
| Platforms | Linux (GCC, Clang), Windows (MSVC), macOS (AppleClang) and **Android** |

---

## 2. What the reference games teach

| Source | Taken | Avoided |
| --- | --- | --- |
| **World of Warcraft** | A private namespace per addon passed as `...`; load-on-demand; declared saved variables; a CPU budget ("script ran too long"); memory and CPU use per addon; an API version that rejects stale addons; non-destructive post-hooks | One global table shared by every addon; UI that attaches anywhere and breaks on every update |
| **Farming Simulator 25** | Lifecycle functions a mod may provide, as `init`, `tick` and `shutdown` here; pre, post and wrap hooks, with the original passed in for overrides; an environment per mod; a versioned manifest | Fully trusted mods; settings and menus injected by hooking the game's internals |
| **Supreme Commander: FA** | Load ordering through `before` / `after` / `conflicts`; coroutines driven by a tick; hooking a module after it loads | Running code just to read a manifest; appending text to the game's source files |
| **VS Code, Blender** (not games) | Contribution points: the host owns named places, and addons declare what goes there | — |
| **Factorio** | Evidence that DAP suits an embedded Lua debugger | — |

---

## 3. Technology

| Concern | Choice | Notes |
| --- | --- | --- |
| Lua | PUC Lua 5.5.1 (MIT), every `.c` file compiled as C++ | A Lua error then unwinds through C++ frames as an exception, so destructors run instead of being skipped by `longjmp`. Lua's symbols get C++ names, so they cannot clash with a C Lua elsewhere in the process, such as a system libmpv built with Lua. |
| Bindings | LuaBridge3 (MIT, header-only, C++17) | Actively maintained; tests Lua 5.1–5.5 in CI. 18.6k lines in 43 headers, no RTTI needed in its core. It has been in release candidates since 2022, so pin the tag and treat an upgrade as a change of its own. |
| Fetching | CPM. Lua is `DOWNLOAD_ONLY` plus our own `add_library` over `src/*.c` without `lua.c` and `luac.c`, compiled as C++. LuaBridge3 is `DOWNLOAD_ONLY` as an `INTERFACE SYSTEM` target | `SYSTEM` also hides LuaBridge3's C++26 `std::is_trivial` deprecation warnings. |
| Manifest, saved variables, settings | `arude::config` (TOML) | The manifest's own schema version comes free, through section `version` and `upgrade()` chains. |
| Introspection | magic_enum, reflect-cpp (both already dependencies) | Binds enums and aggregates without hand-written field lists. |
| Debugger transport | Standalone Asio (already a dependency) and JsonCpp (already fetched, kept private) | DAP is JSON by definition. JSON is confined to `src/script/debug`. |

**Measured, not assumed.** Throwaway builds outside the repository showed:

- LuaBridge3 with Lua 5.5.1 builds on clang 21 and GCC 15 at C++23 and C++26.
- The same builds for arm64 Android with NDK r30.
- libarude itself compiles and links for arm64 Android at C++26. Nothing has
  run on a device yet.
- Binding overhead differs between LuaBridge3 and sol2 by tens of nanoseconds
  per call, in both directions, so performance did not decide the choice.

**Build switches:**

- `ARUDE_NO_SCRIPT` (default `OFF`) follows the polarity of the other
  `ARUDE_NO_*` options. `ON` skips the Lua and LuaBridge3 downloads and all of
  `arude/script`.
- Scripting needs the configuration support. With `ARUDE_NO_CONFIG=ON` and
  `ARUDE_NO_SCRIPT=OFF`, configure fails with a message that says to set both.
- The debug adapter needs Asio, so with `ARUDE_NO_NET=ON` its network
  transport is left out. The transport-free debug session still builds, so it
  can still be tested.

**LuaBridge3 in headers.** It appears only in `arude/script/bind.hpp`, the
template binding builders a consumer instantiates. Hosts that only run scripts
never include it. It is a PUBLIC dependency because of that header, and the
README says so, as it does for reflect-cpp.

---

## 4. Architecture

```
  GUI thread (QML, libarudeqt)          core thread (arude::script)
  ┌──────────────────────────┐          ┌───────────────────────────────────┐
  │ slots, model mirrors,    │ ◀─post── │ engine                            │
  │ restricted QML contexts, │          │  ├─ context: the one lua_State     │
  │ generated settings pages │ ──post─▶ │  ├─ registry (descriptors)         │
  └──────────────────────────┘          │  ├─ signal bridge (4.4)            │
        ▲                               │  ├─ addon_manager + ledgers        │
        │ thread-safe client API        │  ├─ commands, settings             │
  ┌─────┴─────┐                         │  └─ tasks and timers               │
  │  libmpv   │ ◀────── direct calls ── │                                   │
  └───────────┘                         └───────────────────────────────────┘
                                              ▲ DAP over TCP (Asio thread)
                                          VS Code
```

### 4.1 Threading

- **One core Lua state on one thread of its own, owned by the engine.** Every
  Lua call happens on that thread. The thread runs a queue: an
  `stdexec::run_loop` or a one-thread `arude::exec` context, decided in
  phase 1. Reuse what libarude already has before writing a loop.
- **Any thread can post work to the core thread.** This covers signals fired
  elsewhere (4.4), the debugger, and later the RPC. Results come back through
  a callback, or a sender for `arude::exec` users.
- **The GUI thread is reached through a dispatcher the host injects.**
  libarude defines a small interface, "post this functor to the GUI thread",
  and libarudeqt implements it with
  `QMetaObject::invokeMethod(qApp, f, Qt::QueuedConnection)`. It is injected
  into the engine, never global. **Only C++ functors cross to the GUI thread;**
  a Lua function belongs to its state and never runs anywhere else.
- **Blocking rules:**
  - **The GUI thread never blocks.** It never waits for the core thread, so
    the UI never stalls. When the GUI needs an answer from scripts, it asks
    through a query and the answer arrives as a signal (4.4).
  - **The core thread never blocks waiting for the GUI thread.** UI calls from
    scripts are fire-and-forget, or awaited inside a task, which yields
    instead of blocking.
  - **Other threads**, such as libarude's thread pool or libmpv's event
    thread, may wait for the core thread, always with a timeout.

  With no thread waiting on the GUI and the GUI waiting on nobody, a deadlock
  involving the GUI thread is impossible.
- **libmpv** documents its client API as thread-safe. Player functions bound
  into Lua call it directly from the core thread, with no hop to the GUI
  thread.
- **A breakpoint pauses only the core thread.** The UI and the video keep
  running while an addon is stepped through.

### 4.2 The context: one sandboxed Lua state

- **Creation:** `lua_newstate` with our allocator and a seed from
  `luaL_makeseed`. Only the libraries we want are opened, through
  `luaL_openselectedlibs`.
- **Calls into Lua** are protected calls with a traceback handler. Errors go to
  `arude::log` with addon, file and line, and to the engine's
  `sigs().script_error`.
- **Sandbox:**
  - The base environment is a curated, read-only table: safe parts of
    `string`, `table`, `math` and `utf8`, plus `coroutine`, and an `os`
    reduced to `time`, `clock` and `date`.
  - `io`, `debug`, `package.loadlib`, `dofile`, `loadfile` and
    `collectgarbage` are absent unless a permission grants them.
  - `load` accepts text only (mode `"t"`). Lua bytecode can be crafted to
    break memory safety, so it is never loaded.
  - `require` resolves inside the addon's own files through a small virtual
    file system.
- **Budgets:**
  - *Memory:* the allocator counts bytes per addon and refuses allocations
    over the cap.
  - *CPU:* a count hook checks a deadline for each entry into Lua and raises
    "script ran too long".
  - *Reporting:* both are reported per addon.
- **Strict globals (optional):** Lua 5.5's `global` declarations can make
  undeclared globals a compile error. A manifest flag could turn that on per
  addon.
- **Output:** `print` goes to `arude::log` and to the debugger's output stream.

### 4.3 Bindings and the registry

`arude/script/bind.hpp` wraps LuaBridge3. Every registration creates the
binding and also records a descriptor: path, kind, C++ type name, read-only or
writable, documentation. The descriptors feed:

- generated LuaLS `---@meta` stubs, so addon authors get completion and type
  checks;
- generated API documentation;
- the later live-watch pull request.

```cpp
arude::script::module(engine.core(), "player")
  .function("seek", &mpv_player::seek).doc("Seeks to an absolute position.").params("seconds")
  .property("volume", &mpv_player::volume, &mpv_player::set_volume).doc("0 to 100.")
  .signal("file_loaded", player.sigs().file_loaded).doc("A file finished loading.").params("path")
  .enumeration<loop_mode>("loop_mode")                // Names from magic_enum.
  .aggregate<track_info>("track_info")                // Fields from reflect-cpp.
  .type<playlist_item>("playlist_item", [](auto& type) -> void {
    type.property("title", &playlist_item::title).doc("Shown in the playlist.");
  });
```

LuaBridge3 binds a C++ field read-only unless a setter is given, which is the
safer default and the one the builder keeps.

### 4.4 Lua callbacks on `arude::sigslot::sig`

C++ components announce what happens through their signal bundles, reached
with `sigs()` as `arude::signal_owner` provides. Binding a signal makes it
connectable from Lua under the module's `sigs` table. This replaces the
separate event bus of the first draft. No signal name carries an `on_` prefix,
in C++ or in Lua.

**Host side:**

```cpp
struct mpv_player_sigs final
{
  arude::sigslot::sig<void(std::string)> file_loaded;
  arude::sigslot::sig<void(double)> position_changed;
  arude::sigslot::sig<void(double)> seek_finished;
  arude::sigslot::sig<void(std::string)> close_requested;     // The GUI asks...
  arude::sigslot::sig<void(bool, std::string)> close_answered; // ...and hears back.
  arude::sigslot::sig<bool(std::string), arude::sigslot::all_of> file_accepted; // Waits.
};

class mpv_player final : public arude::signal_owner<mpv_player_sigs>
{
  // ...
};

namespace as = arude::script;
as::module(engine.core(), "player")
  .signal("file_loaded", player.sigs().file_loaded)
    .doc("A file finished loading.").params("path")
  .signal("position_changed", player.sigs().position_changed, as::coalesce)
    .params("seconds")
  .signal("seek_finished", player.sigs().seek_finished, as::wait)
  .signal("file_accepted", player.sigs().file_accepted)
    .doc("Return false to refuse the file.").params("path")
  .query("close_requested", player.sigs().close_requested, player.sigs().close_answered)
    .doc("Return false to keep the player open.").params("path");
```

**Script side:**

```lua
local conn = player.sigs.file_loaded:connect(function(path) log.info("loaded " .. path) end)
conn:disconnect()                                  -- Optional; unload does it anyway.

player.sigs.close_requested:connect(function(path) return not has_unsaved_notes() end)
```

**What Lua sees.** Two generic user types, registered once:

| Lua type | Behind it | API |
| --- | --- | --- |
| `arude.signal` | `signal_handle`, not a template | `sig:connect(fn) -> connection` |
| `arude.connection` | `connection_handle` | `conn:disconnect()`, `conn.connected` |

`.signal()` creates a `signal_handle`, owned by the engine, holding the list
of Lua callbacks. It connects one C++ slot to the `sig`; only that slot knows
the signature, and it converts the arguments into Lua values. The handle is
placed in the module's `sigs` table. A new signature never needs a new user
type. Handles are handed to Lua by pointer, so C++ keeps ownership, and they
are destroyed after `lua_close`.

`.signal()` also checks that every argument type is something Lua can hold: a
number, string, bool or enum, or a type bound with `.type<T>()` or
`.aggregate<T>()`. It throws an `arude::exception` naming the missing type, so
the mistake shows at binding time and not at the first emission.

**Whether the sender waits.** This follows the return type:

| Signal | Default | Options |
| --- | --- | --- |
| `void(...)` | The sender does not wait | `as::wait` makes it wait. `as::coalesce` keeps only the latest pending emission; off by default |
| Non-`void`, the result coming from the collector | The sender waits | Cannot be made not to wait, since there would be no result to collect: a compile error |

Combining `as::wait` with `as::coalesce` is a compile error too.

**Timeout.** A sender that waits gives up after a timeout, 1000 ms by
default, set per signal with `as::timeout(std::chrono::milliseconds{...})`, or
`as::no_timeout`. When it expires, the sender continues with whatever answers
have arrived, usually none, and the collector runs over those. Callbacks that
have not started are skipped; one already running finishes, and its result is
dropped. While the debugger has the core thread paused, a waiting sender gets
its answer at once instead of waiting out the timeout.

**The GUI thread never waits.** If a signal that would wait is emitted on the
GUI thread, the bridge does not wait. It logs an error naming the signal and
returns at once with no answers. The GUI asks scripts through a **query**
instead:

- A query pairs a `void` request signal with an answer signal. The answer
  signal's arguments are the collector's result, followed by the request's
  arguments, so the receiver knows which request it answers. The pairing is
  checked at compile time.
- Emitting the request returns at once. The Lua callbacks run on the core
  thread, their results go through the collector (`all_of` in the example),
  and the answer signal is emitted with the result.
- The answer is posted through the GUI dispatcher when the request came from
  the GUI thread, and emitted on the core thread otherwise.
- The timeout applies here too: after 1000 ms the answer is sent with the
  collector run over the answers received so far, and later answers are
  dropped. The host picks the collector knowing that: `all_of` over no
  answers is `true`.

**Emitted on the core thread itself**, for example from a C++ function a
script called, every kind of signal runs its Lua callbacks directly. There is
nothing to wait for and no hop between threads.

**Arguments are copied in every mode.** A timed-out sender may continue while
Lua is still about to use the arguments, so a reference could dangle. A raw
pointer or a non-copyable type is rejected at compile time with a
`static_assert` saying why. Large or non-copyable data goes through
`std::shared_ptr`.

**Lifetime and order:**

- One C++ slot per bound signal, connected with sigslot's tracking of a
  `std::weak_ptr` to the core state's mailbox. A signal that fires after the
  state has gone posts nothing, and a delivery in progress keeps the mailbox
  alive until it finishes.
- That connection lives in the context as a `scoped_connection`, released
  before `lua_close`.
- Each Lua connection is recorded in its addon's ledger, so unloading an addon
  disconnects exactly its own callbacks.
- An error in one callback is reported against its addon, and the remaining
  callbacks still run. An addon that keeps failing is disabled and announced
  through the engine's `sigs().addon_failed`.
- Callbacks run in connection order, which follows addon load order.
  Emissions of one signal arrive in the order they were made.

**Documentation.** `.doc(text)` and `.params(names...)` are optional and
chained after any binding. They are never used at runtime. They go into the
registry, and from there into the generated LuaLS stubs, the API reference,
and later the RPC's `describe`. `.params()` exists because C++ signatures have
no parameter names: without it a stub can only say `fun(arg1: string)`.

**Binding a whole bundle (to verify).** `.signals(player.sigs())` could bind
every member of a bundle under its field name, read through reflect-cpp, with
default options. Signals that need options are then bound one by one. Whether
reflect-cpp reflects an aggregate of non-copyable `sig` members has to be
checked first.

**Signals from scripts:**

- Scripts cannot emit host signals unless the host binds one as emittable.
- For addon-to-addon communication, `signals.new()` creates a Lua-side signal
  with the same `connect`, `disconnect` and `emit` API, shared through
  `addon.exports`.

### 4.5 Addon lifecycle: init, tick, shutdown

The manifest names one entry file, `main`. Running it returns the addon's
module table. The module **may** provide any of three functions, and an addon
that provides none of them is valid:

```lua
local addon_id, ns = ...
local M = {}

function M.init()                 -- The addon is being initialised.
  player.sigs.file_loaded:connect(function(path) ns.last = path end)
end

M.tick_rate = 30                  -- Hz, 1 to 1000; optional, see below.
function M.tick(dt)               -- dt: seconds since this addon's previous tick.
end

function M.shutdown()             -- Called before the addon is removed.
end

return M
```

- **`init()`** runs once the addon's environment exists and its saved
  variables are restored. This is where an addon connects to signals,
  implements commands, and starts tasks. Addons initialise in load order, so
  a dependency is always initialised first.
- **`shutdown()`** runs before the addon is removed: when it is disabled,
  reloaded or unloaded, and when the engine shuts down. Addons shut down in
  reverse load order. Saved variables are written after it returns.
- **The ledger cleans up regardless.** Everything an addon registered, from
  `init` or anywhere else, is released after `shutdown`, even if `shutdown`
  forgot it or is absent. `shutdown` is for the addon's own work, such as
  saving state; it never has to disconnect anything.
- **Errors:**
  - If `init` fails, the addon is marked `failed` and its ledger is released.
    `shutdown` is not called for an addon whose `init` did not finish.
  - An error in `shutdown` is logged, and the ledger is released anyway.
  - An error in `tick` is isolated like any callback error. An addon that
    keeps failing is shut down and marked `failed`.

**Tick rate.** Each addon chooses how often its `tick` runs, between **1 Hz
and 1000 Hz**:

- `M.tick_rate` sets the starting rate. Without it the rate is 60 Hz.
- `addon:tick_rate(hz)` changes it at any time, for example to tick fast
  while something is animating and slowly otherwise. `addon:tick_rate()`
  returns the current value. A value outside 1 to 1000 raises an error naming
  the range. Fractions are allowed, such as 2.5 Hz.
- `dt` is the real time since that addon's previous tick, not the nominal
  period. An addon that fell behind gets one call with a larger `dt`, not a
  burst of catch-up calls.
- An addon without a `tick` function costs nothing per tick.
- Addons due at the same moment tick in load order.

**Tick scheduler (this work) and tick driver (later pull request).** The
scheduler lives in the engine and runs on the core thread. It knows each
addon's rate and when its next tick is due, and exposes two operations:

```cpp
// Runs the tick of every addon that is due at or before now, on the core thread.
auto run_due(std::chrono::steady_clock::time_point now) -> void;

// When the next tick is due, or nothing if no addon has a tick function.
[[nodiscard]] auto next_due() const -> std::optional<std::chrono::steady_clock::time_point>;
```

The driver, which comes in a later pull request, decides when `run_due` is
called. It will either run its own timer, sleeping until `next_due()`, which
honours 1000 Hz without spinning when nothing is due, or let the host drive
it from outside. Until then, tests call `run_due` with a fake clock, which
also makes the scheduler fully testable.

**The same clock** drives tasks and timers, and the once-per-tick batching of
UI model updates (4.7):

- `tasks.spawn`, `tasks.wait(seconds)`, `timer.after` and `timer.every`.
- `tasks.await(sender)` suspends until an `arude::exec` sender completes,
  without blocking the thread.

**Hooks** cover script-on-script extension: `hooks.pre`, `hooks.post` and
`hooks.wrap(target, "name", function(super, ...) ... end)`. They are chains
the registry owns, so unloading removes exactly the hooks an addon added.

### 4.6 Addons

**Layout:** `addons/<id>/addon.toml`, Lua files, `qml/`, `icons/` and locale
files. Zip packages come later.

**Manifest.** Contributions are covered in 4.7.

```toml
[addon]
version = 1                       # Manifest schema version.
id = "subtitle_tools"
name = "Subtitle tools"
addon_version = "1.2.0"
api = 1                           # Host API level; the host accepts [min, current].
authors = ["Someone"]
main = "main.lua"                 # Entry file; it returns the module, and may require others.
dependencies = ["libfoo >=1.0"]
optional_dependencies = []
conflicts = []
load_before = []
load_after = []
load_on_demand = false
saved_variables = ["SubtitleToolsDB"]
permissions = []                  # For example "qml.trusted", "filesystem.read".
```

**Loading pipeline:**

1. **Discover** the addon folders.
2. **Parse and validate** the manifests: schema version, `api` range, unique
   ids, an entry file that exists.
3. **Resolve** dependencies, conflicts and ordering. Cycles are reported by
   name, and an addon whose requirements fail is marked `failed`, along with
   everything that depends on it.
4. **Load** each addon, in load order:
   - create its environment;
   - restore its saved variables;
   - run its entry file with `addon_id, ns`, which returns the module;
   - call `init` if the module has one;
   - register `tick` with the scheduler if the module has one.

**State machine:** `discovered → resolved → initialised → shut down`, with
`failed` reachable from any state. Disabling an addon is shutting it down;
enabling it again loads and initialises it afresh. Changes are announced
through the engine's `sigs().addon_state_changed`.

**Ledger.** Every registration goes through the addon's context: signal
connections, hooks, tasks, timers, commands, contributions, registry entries.
Removing an addon calls `shutdown`, writes saved variables, then releases the
ledger in reverse order. Hot reload is shutdown and removal, then load and
`init`.

**Environments.** Each addon gets:

- its own environment, falling back to the read-only host API;
- `ns`, private to its own files, shared with every file it requires;
- `addon`, its handle;
- `addons.get(id).exports`, the explicit way to share, which also implies load
  order.

**Saved variables** are written through `arude::config` at unload and
shutdown. Only data is persisted: scalars and tables of them.

**Permissions:**

| Permission | Unlocks |
| --- | --- |
| `filesystem.read`, `filesystem.write` | Scoped to the addon's data folder unless widened. |
| `network` | Host-provided network helpers. |
| `debug_library` | The raw `debug` library; developer mode only. |
| `qml.trusted` | Unrestricted QML and the escape hatch to the app's QML tree. |
| `trusted` | Host functions marked protected. |

### 4.7 UI: contribution points

The application owns the places (slots), the layout, the window chrome and the
styling. Addons declare in the manifest what they contribute.

**Slots:** `main_menu`, `control_bar`, `playlist_item.context_menu`,
`video_overlay`, `status_bar`, `settings`, `notifications`, `dialogs`,
`command_palette`.

**Contribution types:**

1. **Commands**, the foundation: id, title and icon, implemented in Lua with
   `commands.implement(id, fn)`. Menus, the control bar, keybindings and the
   command palette all refer to commands. The later RPC pull request can
   invoke them too.
2. **Menu and control-bar entries:** slot, command, group, order.
3. **Keybindings:** command and key. The user can override them.
4. **Settings:** a schema of type, default, range and label. libarudeqt
   generates the settings page, so an addon that only needs settings ships no
   QML. Values persist through `arude::config`. Scripts read
   `addon.settings.<key>` and are told of changes.
5. **Panels:** QML content placed into `video_overlay` or `status_bar`, or a
   custom page under `settings`. Overlays let input pass through unless they
   declare `interactive = true`.
6. **Notifications and dialogs:** Lua calls (`ui.notify`, `ui.confirm`,
   `ui.prompt`) that libarudeqt shows with app components.

```toml
[[addon.commands]]
id = "subtitle_tools.shift_forward"
title = "Shift subtitles forward"
icon = "icons/forward.svg"

[[addon.menus]]
slot = "playlist_item.context_menu"
command = "subtitle_tools.shift_forward"
group = "subtitles"
order = 10

[[addon.keybindings]]
command = "subtitle_tools.shift_forward"
key = "Ctrl+Right"

[[addon.settings]]
key = "step_ms"
type = "integer"
default = 100
min = 10
max = 5000
label = "Shift step (ms)"

[[addon.panels]]
id = "subtitle_tools.overlay"
slot = "video_overlay"
qml = "qml/Overlay.qml"
```

**Load on demand works with UI.** Contributions are data, so menus and
keybindings appear before an addon's Lua has loaded, and the first invocation
loads it. Unloading removes them through the ledger.

**QML and Lua talk through models.** Each panel gets an `addon` object: a
`model` mirrored from a Lua table, plus `emit(name, value)` and
`invoke(command)`. Model updates from Lua are batched and posted to the GUI
thread once per tick. QML's `emit` posts an event to the core thread.

```lua
local overlay = ui.panel("subtitle_tools.overlay")
overlay.model.text = "Delay +100 ms"
overlay:on("dismissed", function() overlay.model.text = "" end)
```

**Restricted QML**, the default. To be proven in a libarudeqt prototype:

- A QML context per addon, containing only `addon` and the theme.
- A URL interceptor that lets an addon's QML load only its own files and an
  allow-list of modules: QtQuick, QtQuick.Controls, QtQuick.Layouts and the
  app's `App.Addon` controls.
- A network access manager that refuses requests.
- A watchdog that stops runaway QML JavaScript through
  `QJSEngine::setInterrupted()`.
- Extra handling for escape routes such as `Qt.openUrlExternally`.

**Trusted QML** (`qml.trusted`) lifts those limits and may reach the app's
QML tree. It can break whenever the app's UI changes, as WoW addons do.

**Split between the libraries:**

- **libarude** parses and validates contributions; holds commands, the
  settings schema and settings storage; runs the ledger and the signal bridge;
  and defines the GUI-dispatcher interface.
- **libarudeqt** implements the dispatcher; hosts the slots, model mirrors and
  restricted contexts; provides the `App.Addon` controls; and generates the
  settings pages, command palette, notifications and dialogs.

### 4.8 Debugger

- **A DAP adapter inside the app** (`src/script/debug`) listens on TCP through
  Asio.
- **The DAP logic is separate from its transport**, so it is tested in process
  without sockets.
- **VS Code first tries the extension-free route.** The built-in debugger type
  is reused, and its adapter is bypassed by `debugServer`:

  ```json
  { "name": "Attach to app", "type": "node", "request": "attach", "debugServer": 4711 }
  ```

  The user setting `"debug.allowBreakpointsEverywhere": true` allows
  breakpoints in `.lua` files. If this route fails in practice, a minimal
  extension that only registers a debugger type is the fallback.
- **Features:**
  - line, conditional and hit-count breakpoints, and logpoints;
  - break on error, before error isolation swallows it;
  - step in, over and out, through Lua line, call and return hooks. The line
    hook is installed only while breakpoints or a step are active.
  - call stack; Locals, Upvalues and Addon scopes;
  - `evaluate` in the paused frame, sandboxed;
  - `setVariable`;
  - `print` and log output.
- **Variables are lazy by protocol.** The client fetches only what it shows,
  and large tables come in pages.
- **One generic addition: expanding bound objects.** LuaBridge3 serves
  properties through getters in metatables, so the adapter calls those getters
  to show a bound object's or namespace's properties. Registered C++ variables
  need nothing else.
- **Pausing:** a breakpoint stops the core thread inside the hook. The adapter
  thread hands every request that touches Lua to that thread, which runs a
  nested command loop until it is told to continue. The GUI thread never waits
  on the core thread, so a breakpoint cannot freeze the UI.

### 4.9 Tooling

- **LuaLS stubs** are generated from the registry.
- **`examples/script/`** holds a sample host with two addons and a
  `.vscode/launch.json`.

### 4.10 Later pull request: remote calls and live watching

These are carried by the owner's RPC; libarude defines only the interface:

- `describe`;
- `invoke(command, args)`;
- `read` and `write` of registered variables;
- `subscribe` and `unsubscribe` to paths or groups, reporting changes only.

Watching is opted into per variable or group: the host decides what may be
watched, and the client decides what is watched. Values travel as a small
value tree matching Lua's types. `watched<T>` arrives with this pull request.

---

## 5. Application-side notes (not libarude)

- **libmpv:** before `mpv_initialize()`, set `load-scripts=no` and turn off
  each built-in script your mpv version has: `osc`, `ytdl`,
  `load-stats-overlay`, `load-console`, `load-auto-profiles`, `load-select`,
  `load-commands`, `load-positioning`, `load-context-menu`. Where the build is
  your own (Android, Windows), configure libmpv with `-Dlua=disabled`. This
  costs yt-dlp URL playback, which can come back later as an addon.
- **Android CI** would need Catch2's test discovery deferred, or run through
  an emulator. Configure-time discovery tries to execute the arm64 binaries on
  the build machine.

---

## 6. File layout

```
include/arude/script.hpp            Umbrella; not included by arude.hpp when ARUDE_NO_SCRIPT is defined.
include/arude/script/
  engine.hpp              Core thread, context, services; injected GUI dispatcher.
  context.hpp             The lua_State: sandbox, budgets, mailbox.
  gui_dispatcher.hpp      Interface libarudeqt implements.
  bind.hpp                Module, type, enum, aggregate, signal builders (includes LuaBridge3).
  signal_options.hpp      wait, coalesce, timeout, no_timeout.
  registry.hpp            Descriptors; free of LuaBridge3.
  hooks.hpp
  tasks.hpp
  tick_scheduler.hpp      Per-addon tick rates; run_due() and next_due().
  script_error.hpp
  addon/
    manifest.hpp           Section types, including contributions.
    addon.hpp              Handle and state enum.
    addon_context.hpp      The ledger.
    addon_manager.hpp
    dependency_resolver.hpp
    saved_variables.hpp
    vfs.hpp
  ui/
    commands.hpp           Command registry; also used later by the RPC.
    settings.hpp           Schema and storage.
    contributions.hpp      Validated contributions handed to the host.
  debug/
    debug_session.hpp      DAP logic, free of transport.
    dap_server.hpp         Asio; absent with ARUDE_NO_NET.
  tooling/
    stub_writer.hpp
  detail/                  Allocator, hooks, LuaBridge3 glue.
src/script/                Mirrors the above.
test/script/               Catch2, tag [script]; Lua fixtures in test/script/fixtures/.
examples/script/
```

The engine announces through a `signal_owner` bundle, named as the conventions
ask: `script_error`, `addon_state_changed`, `addon_failed`, `command_added`.

---

## 7. Phases

Each phase is one pull request or a short series. Each keeps line coverage at
or above 95% and lands with its README section.

| # | Phase | Delivers | Exit criteria |
| --- | --- | --- | --- |
| 0 | **Build** | CPM for Lua 5.5.1 as C++ and LuaBridge3; `ARUDE_NO_SCRIPT`; a smoke test | Green on every row of `build.yml`, and on tidy and coverage. An Android compile check is optional. |
| 1 | **Core state** | Engine, core thread and mailbox, posting from any thread, GUI-dispatcher interface, sandbox, budgets, error routing, `print`, virtual-file-system `require` | Hostile-script suite (bytecode, `string.rep` bomb, endless loop, `io` access) fails safely. Posting from pool threads is clean under a thread sanitiser. |
| 2 | **Bindings and registry** | `bind.hpp`, descriptors, enums, aggregates, LuaLS stub writer | Generated stubs pass LuaLS without diagnostics. |
| 3 | **Signals and callbacks** | Signal binding with waiting by return type, `wait`, `coalesce` and timeouts, queries, script signals, hooks, tasks and timers, `await` on senders, error isolation | Tearing the engine down mid-emission is clean; a waiting signal times out while a script is stuck; a waiting emission on the GUI thread returns at once. |
| 4 | **Addons** | Manifest, discovery, resolver, environments, `init` / `tick` / `shutdown` with the tick scheduler, ledger, saved variables, permissions, load-on-demand, hot reload, commands, settings, contribution validation | The sample host loads two addons, reloads one, and nothing it registered survives. |
| 5 | **Debugger** | DAP session and Asio transport, VS Code attach, breakpoints, stepping, variables with getter expansion, evaluate, break on error | VS Code attaches to the sample host, stops in an addon and edits a bound value. |
| 6 | **libarudeqt** | Dispatcher, slots, model mirrors, restricted and trusted QML, `App.Addon` controls, generated settings, command palette, notifications, dialogs | A restricted addon cannot load outside files, reach the network, or hang the GUI. |
| 7 | **Tick driver** (later pull request) | Own timer sleeping until `next_due()`, or host-driven | Holds 1000 Hz when asked, and idles when no addon ticks. |
| 8 | **Remote and watch** (later pull request) | Interface for the owner's RPC, `watched<T>`, per-variable opt-in | — |
| 9 | **Later** | `when` conditions, zip packages, signed addons, localisation, profiler view | — |

---

## 8. Risks

- **LuaBridge3 has no final release.** API changes between release candidates
  are possible. It sits behind `bind.hpp`, so a change, or a switch of
  library, stays inside `src/script` and that header.
- **Lua compiled as C++** means a consumer cannot link C Lua modules against
  our Lua. The sandbox forbids native modules anyway.
- **Restricted QML** is defence in depth, not a guarantee, and its escape
  routes must be enumerated in the prototype.
- **Hook unloading** is exact only for registry-owned hooks. An addon that
  patches an exported table directly bypasses the ledger.
- **Android** has been compiled, not run.

---

## 9. Open questions

1. **Owner's RPC:** deferred to the later pull request.
2. **Binding a whole signal bundle** through reflect-cpp (4.4): verify in
   phase 3.
