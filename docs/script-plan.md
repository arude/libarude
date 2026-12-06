# Plan: Lua scripting in `arude/script`

Status: phases 0, 1 and 2 are implemented; see the phase table in section 7.
Where the implementation settled a detail or departed from this plan, the
section concerned says so.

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
| Base library | `arude.log` (addon records to channel `lua_addon.<addon_id>`), `inspect`, `info`, `time`, `table`, `string`, `enum.name`, `sig:once`, `.async_function()`, `.deprecated()`. Framework services under `arude`, host modules top-level. A few parts in embedded Lua (`prelude.lua`) |
| Bundled addons | Applications may ship features as addons. User copies override bundled ones by id; nothing writes to the bundled location. Bundled addons are trusted while their SHA-256 list matches |
| Files | `arude.vfs` with virtual paths only (`addon:`, `data:`, `cache:`, host mounts). User-chosen files come as dialog handles; bound path parameters are checked |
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
  └──────────────────────────┘          │  ├─ signal bridge (4.5)            │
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
  elsewhere (4.5), the debugger, and later the RPC. Results come back through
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
    through a query and the answer arrives as a signal (4.5).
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
  `sigs().script_failed`, once the engine has signals (phase 3).
- **Sandbox:**
  - The base environment is a curated, read-only table: safe parts of
    `string`, `table`, `math` and `utf8`, plus `coroutine`, and an `os`
    reduced to `time`, `clock` and `date`.
  - `io`, `debug`, `package.loadlib`, `dofile`, `loadfile` and
    `collectgarbage` are absent unless a permission grants them.
  - `load` accepts text only (mode `"t"`). Lua bytecode can be crafted to
    break memory safety, so it is never loaded.
  - `setmetatable` refuses a metatable with a `__gc` field. Lua runs
    finalizers with its debug hooks switched off, so the time limit could
    never stop one that does not return, and Lua only marks a table for
    finalization if `__gc` is there when `setmetatable` is called.
  - `require` resolves inside the addon's own files, through the `addon:`
    mount of the virtual file system (4.7).
- **Budgets:**
  - *Memory:* the allocator counts bytes per addon and refuses allocations
    over the cap.
  - *CPU:* a count hook checks a deadline for each entry into Lua and raises
    "script ran too long". From then on it runs on every instruction, so a
    script that catches the error with `pcall` unwinds anyway instead of
    looping forever around it. A pattern match inside `string.find` and its
    kin runs in C without VM instructions, so a pathological pattern is the
    main thing the hook cannot interrupt.
  - *Reporting:* both are reported per addon.
- **Strict globals (optional):** Lua 5.5's `global` declarations can make
  undeclared globals a compile error. A manifest flag could turn that on per
  addon.
- **Output:** `print` goes to `arude::log` and to the debugger's output stream.

### 4.3 The base library: what every state gets

When the engine creates the core state, `context::init()` registers the base
library before any addon runs. Ctors do no fallible work, so it lives in an
init function rather than the ctor. Each part has its own registration
function in `src/script/lib/`, called from one place:

```cpp
namespace arude::script::detail
{

///
/// Registers arude.log: debug, info, warn, error, critical, enabled.
/// \param state A fresh state, before any script has run.
///
auto register_log(lua_State& state) -> void;

///
/// Registers the whole base library in dependency order; called by context::init().
/// \param state A fresh state, before any script has run.
/// \param info  Application name and version, API level, platform.
///
auto register_base_library(lua_State& state, const base_library_info& info) -> void;

} // namespace arude::script::detail
```

These are not public: hosts get the base library by creating an engine, and
add their own modules through `bind.hpp`.

**Global names.** Framework services live under one global, `arude`, so they
can never collide with host modules or addon names. Host modules, such as
`player`, are top-level globals named by the host. Two globals stay
top-level: `addon`, the per-addon handle, and `ui`, which belongs to
libarudeqt.

#### `arude.log`, matching `arude::log_level`

```lua
arude.log.info("player", "Loaded file")
arude.log.debug("player", "Position %.2f of %.2f", pos, len) -- Formatted only if debug is on.
if arude.log.enabled("debug") then
  arude.log.debug("dump", arude.inspect(big_table))          -- Skip expensive work entirely.
end
```

- **Levels:** `debug`, `info`, `warn`, `error` and `critical`, the names of
  `arude::log_level`.
- **Formatting is lazy.** Extra arguments mean `string.format(message, ...)`,
  applied only after the level check passes. That is the closest Lua gets to
  the early-out of the `ARUDE_LOG` macros, since Lua evaluates arguments
  before the call. `arude.log.enabled(level)` covers the rest.
- **Non-string messages** go through `tostring`.
- **Attribution.** Every record from an addon goes to the channel
  `lua_addon.<addon_id>`, whatever channel the script passed. An addon can
  therefore never write to a host channel, and `log_config`'s per-channel
  levels filter per addon under one predictable name. The channel the script
  passed is kept at the front of the message as `[channel]`, and the source
  `file:line` is appended:
  `[lua_addon.subtitle_tools] [player] Loaded file (main.lua:12)`.
- **Untrusted addons cannot flood the log.** Each addon may write 200
  records per second; beyond that, records are dropped and one summary record
  per second says how many. Messages are cut at 16 KiB.
- **`print(...)`** writes `info` records to `lua_addon.<addon_id>`.

#### The rest of the base library

All of these are part of the base library:

| Name | What | Why |
| --- | --- | --- |
| `arude.inspect(value, {block = true})` | Readable text for any value, tables included: cycle-safe, depth-limited, sorted keys, round-trip numbers | Logging and debugging tables. Nanosurf vendors serpent for this (`util.to_string`). Written in C++ here, so the debugger shows values the same way and no third-party Lua file has to be vendored. |
| `arude.info` | Application name and version, API level, libarude version, Lua version, platform (`linux`, `windows`, `macos`, `android`) | Addons can adapt to their host without guessing. |
| `arude.time.now()`, `arude.time.wall()` | Monotonic seconds as a float; wall-clock time | The sandbox trims `os`, and `os.clock` is CPU time, not elapsed time. |
| `arude.table` | `deep_copy`, `deep_compare` (a list of differences), `merge`, `keys`, `values`, `lock` (reject new keys), `readonly` (reject all writes) | Nanosurf's most used helpers (`deep_copy`, `deep_compare`, `table_append`, `lock_table`). `readonly` is also how the host API is protected. |
| `arude.string` | `split`, `join`, `trim`, `starts_with`, `ends_with` | Missing from Lua's standard library and rewritten by every addon otherwise. |
| `arude.enum.name(enum_table, value)` | Reverse lookup for bound enums, which are tables of name to value | What nanosurf's `num_table_invert` and enum maps are for. |
| `arude.traceback` | `debug.traceback`, for `xpcall` | The `debug` library is removed by the sandbox; this one function is safe and needed for error handling. |
| `sig:once(fn)` | Connect for one emission only | Nanosurf passes the connection into the slot (`connect_extended`) so a slot can disconnect itself; `once` covers the common case more simply. |
| `.async_function(name, trigger, completion_signal, handler)` (binding builder) | Wraps "start an operation, then wait for its completion signal" into something a task can await: `local result = arude.tasks.await(stage.move_to(10))` | Nanosurf's `register_blocking_function` blocks the script thread on a future. Our one core thread must never block, so here the task yields and the other addons keep running. |
| `.deprecated(api_level)` (binding builder) | Marks a function, property or signal as removed at an API level. First use logs a warning naming the addon, and stubs get `---@deprecated` | Nanosurf's `register_deprecated`; it ties into the manifest's `api` level. |

**Framework services move under `arude` too:** `arude.tasks`,
`arude.timer`, `arude.hooks`, `arude.commands`, `arude.signals` and
`arude.addons`.

**Taken from nanosurf as ideas, not needed as code:**

- `root.init_complete`: the addon state machine already says whether
  loading finished.
- `prequire`: `require` runs inside protected calls and the addon's `init`
  error handling.
- `make_property`: LuaBridge3 properties give C++ values property syntax.
- Layers: permissions and `deprecated` cover trust and API stability.
- `buffered_file_writer`, `to_snake_case`: specific to nanosurf's code
  generation and its Python compatibility.

#### Error handling

Lua's own `pcall` and `xpcall` stay in the sandbox, so a script gets
`ok, result` the usual way. Nanosurf's `prequire` was `pcall(require, ...)`
plus logging and an `init_complete` flag. The engine does the logging, and
the addon state machine replaces the flag, so plain `pcall` is all that is
left:

```lua
local ok, result = pcall(player.seek, 30)             -- ok == false: result is the error.
local ok, mod = pcall(require, "optional_feature")    -- What prequire did.
local ok, err = xpcall(risky, arude.traceback, arg)   -- With a stack trace.
```

- **Uncaught errors are still handled.** Every way into an addon runs inside
  a protected call with a traceback handler: `init`, `tick`, `shutdown`,
  signal callbacks, commands and tasks. An uncaught error is logged to
  `lua_addon.<addon_id>` with its traceback, counted against the addon, and
  the remaining callbacks still run. Scripts use `pcall` only where they want
  to recover.
- **`arude.traceback`** is `debug.traceback`, the one function of the
  removed `debug` library that scripts still get, for use with `xpcall`.
- **`pcall` works across a yield** since Lua 5.2, so
  `pcall(arude.tasks.await, op)` works inside a task.
- **`require` raises for a missing module,** listing the virtual paths it
  searched, such as `addon:/optional_feature.lua`.

**Two kinds of failure, two styles,** following libarude's C++ rule:
exceptions for what should not happen, `std::expected` where failure is
expected.

| Kind | In C++ | In Lua | Example |
| --- | --- | --- | --- |
| Should not happen: wrong argument types, an invalid path, permission denied | The bound function throws `arude::exception` | A Lua error carrying the exception's message and C++ call site | `arude.vfs.read("../x")` |
| Expected: a missing file, a cancelled dialog, the network down | The bound function returns `std::expected<T, E>` | Returns `value`, or `nil, err`, the Lua idiom of `io.open` | `arude.vfs.read("data:/missing.txt")` |

```lua
local text, err = arude.vfs.read("data:/history.txt")
if not text then
  if err.code == "not_found" then text = "" else arude.log.warn("history", "read failed: %s", err) end
end
```

**The error object** is a table:

- `code`: the C++ error enum's name through magic_enum, such as
  `"not_found"`, so scripts compare stable strings rather than message text.
- `message`: readable text.
- `tostring(err)` returns the message.

An error type that is just a string arrives as that string.

**Exceptions need our own translation too.** LuaBridge3 turns a
`std::exception` thrown by a bound function into a Lua error, and nothing
else. `arude::exception` is not a `std::exception` unless
`ARUDE_EXCEPTION_RUNTIME_ERROR_BASE` is set. Any other exception escapes into
Lua's own catch-all, which marks an error but leaves no message. `bind.hpp`
therefore wraps every bound function and catches everything. An
`arude::exception` becomes a Lua error with its message and call site, and
anything else goes through `arude::exception_report()`. Phase 0's smoke test
found this.

**`std::expected` needs our own conversion.** LuaBridge3 converts it, but on
failure it pushes only `nil` and drops the error. `bind.hpp` therefore
recognises functions returning `std::expected` and returns `value` or
`nil, err` itself.

#### C++ and Lua: where each part is written

The base library is split by what each part needs:

| In C++ (`src/script/lib/*.cpp`) | In Lua (`src/script/lua/*.lua`) |
| --- | --- |
| `arude.log`, `arude.inspect`, `arude.info`, `arude.time`, `arude.traceback`, `arude.enum.name`, `sig:once`, and everything behind `.async_function()` and `.deprecated()` | `arude.table` and `arude.string` |
| These touch C++ state (the log, clocks, the registry, signals) or must stay in step with the debugger's way of showing values | Pure table and string work, which is shorter and clearer in Lua and needs nothing from C++ |

**`prelude.lua` plays the role of nanosurf's `main.lua`.** The engine runs it
right after the C++ parts are registered. It requires the Lua parts, attaches
them to `arude`, and makes the whole `arude` table read-only before any addon
runs. There is no `init_complete` flag: the prelude runs inside a protected
call, and if it fails, `context::init()` throws an `arude::exception` with the
Lua error and traceback.

**The Lua files are embedded in the library at build time,** not loaded from
disk. A CMake script turns each file into a string in a generated `.cpp`.
That keeps it portable, with no Python or shell needed (Windows contributors).
The result:

- Nothing to install next to the application, and no search path to get
  wrong.
- It works inside an Android APK, where packaged files have no ordinary file
  system path.
- Addons cannot replace framework code by placing a file of the same name.

**Lua files follow the C++ rules where they apply:**

- The licence header from `support/template_file_header.hpp`, written with
  `---` comments. A `support/template_file_header.lua` copy is added.
- English comments that start with a capital letter.
- `snake_case` names.
- Formatting by StyLua with a checked-in `.stylua.toml`, the counterpart of
  `.clang-format`.

**Tests.** They are Catch2 tests that run the Lua functions through a real
state. gcovr's 95% line coverage counts only C++, so the Lua parts are held to
the same standard by their tests, not by the coverage number.

**Addons have a `main.lua` of their own:** the entry file named in their
manifest (4.6). `examples/script/addons/` holds two complete ones, the second
depending on the first.

### 4.4 Bindings and the registry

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

**Where LuaBridge3 is used, and where not.** LuaBridge3 converts arguments
and results, and serves bound C++ classes as userdata. A module, though, is a
table of our own, not a LuaBridge3 namespace. A namespace keeps its
metamethods as fields of the table itself, so `pairs(player)` and
`arude.inspect(player)` would list `__index` and `__newindex` and miss every
property, and a plain `player.seek = nil` would overwrite a bound function.
Our module table is empty, read-only and opaque:

- `__index` finds functions, values and submodules, then calls a property's
  getter.
- `__newindex` calls a property's setter, and refuses everything else.
- `__pairs` lists members and properties, with their current values, so
  `arude.inspect` and the debugger show a module without knowing about
  bindings.
- The table is in the prelude's set of frozen tables, so `rawset` refuses it
  too, and the freeze leaves it alone.

The state's own setup (allocator, hooks, loading, protected calls) and
`arude.inspect` stay on Lua's C API, which is what it is for.

**What else the builder settles:**

- **Objects.** `module(core, "player", player)` binds member functions and
  getters to that object. Free functions and lambdas need no object. The host
  keeps the object alive as long as the context.
- **Threads.** The builder runs on the core thread, so a host binds inside
  `engine.call()` or `engine.post()`. Each registration runs in a protected
  call, so running out of memory throws instead of ending the process.
- **Lifetime of results.** A bound function may return values, and
  `std::shared_ptr` to a bound type, but not a raw pointer or a reference to
  one: a script could keep it past the object's life. That is a
  `static_assert`.
- **Enums** cross as integers. A value from Lua is checked against the
  enumerators, so a script cannot make an enum value C++ never defined.
- **Aggregates** cross as tables, copied both ways, with fields from
  reflect-cpp. Whether a type crosses as a table or as userdata is decided at
  compile time, so an aggregate opts in with a trait.
- **A type Lua cannot hold** as a parameter or result is refused at binding
  time, with an exception naming the type.
- **`.async_function()` moves to phase 3,** which brings the tasks it
  depends on.
- **Deprecation before addons.** Until phase 4 there is no addon to name, so
  the first use of each deprecated element logs one warning on the channel
  `lua`, and `registry::deprecated_uses()` lists what was used.
- **`.path_param()` before addons** checks that the argument keeps the path
  rules, names a mount, and, for `access::write`, a mount that can be written.
  Permissions join the check in phase 4.
- **The base library moves onto the builder.** `arude.info`, `arude.time`,
  `arude.enum`, `arude.log`, `arude.inspect` and `arude.traceback` are
  registered through it, so they get descriptors and stubs like any host
  module. Functions that take any number of arguments stay `lua_CFunction`s
  and declare their signature for the stubs by hand.

#### Deprecation: an example

The **API level** is one integer the host raises whenever its scripting API
changes. An addon's manifest says which level it was written for
(`api = 3`). The host accepts addons from a minimum level up to its current
one. Deprecation lets the host change its API without breaking addons
overnight.

**API level 3.** The player has `seek(seconds)`.

**API level 4.** The host adds a better function and marks the old one:

```cpp
arude::script::module(engine.core(), "player")
  .function("seek_to", &mpv_player::seek_to).doc("Seeks to a position.").params("seconds", "mode")
  .function("seek", &mpv_player::seek).deprecated(6, "player.seek_to");  // Removed at level 6.
```

`.deprecated(removed_at, replacement)` takes the level at which the element
will be removed, and optionally what to use instead.

**An old addon keeps working.** It was written for level 3 and still calls
the old function:

```lua
player.seek(30)  -- Works at levels 4 and 5.
```

The first call from each addon logs one warning, not one per call:

```
[lua_addon.old_addon] [deprecated] player.seek is deprecated and will be removed at API 6; use player.seek_to (main.lua:8)
```

**Addon authors see it before running anything.** The generated LuaLS stubs
carry the mark, so VS Code strikes `seek` through and shows the hint:

```lua
---@deprecated Removed at API 6. Use player.seek_to.
function player.seek(seconds) end
```

**The host can ask who still uses it.** `engine.deprecated_uses()` lists
addon, element and removal level, so an addon manager can tell the user which
addons will stop working with the next update.

**API level 6.** The host deletes the binding and raises its minimum
accepted level to 6. An addon written for level 3 is refused at load with a
clear reason ("written for API 3; this application supports 6 to 6"). It no
longer fails halfway through with "attempt to call a nil value".

Functions, properties, signals, types and whole modules can all be marked.

### 4.5 Lua callbacks on `arude::sigslot::sig`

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
local conn = player.sigs.file_loaded:connect(function(path) arude.log.info("player", "loaded %s", path) end)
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

**Binding a whole bundle.** `.signals(player.sigs())` binds every member of
a bundle under its field name, read through reflect-cpp, with default
options. A signal that needs options is bound with `.signal()` first, and the
bundle leaves it as it is.

**Signals from scripts:**

- Scripts cannot emit host signals unless the host binds one as emittable.
- For addon-to-addon communication, `arude.signals.new()` creates a Lua-side signal
  with the same `connect`, `disconnect` and `emit` API, shared through
  `addon.exports`.

### 4.6 Addon lifecycle: init, tick, shutdown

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
UI model updates (4.8):

- `arude.tasks.spawn`, `arude.tasks.wait(seconds)`, `arude.timer.after` and `arude.timer.every`.
- `arude.tasks.await(sender)` suspends until an `arude::exec` sender completes,
  without blocking the thread.

**Hooks** cover script-on-script extension: `arude.hooks.pre`, `arude.hooks.post` and
`arude.hooks.wrap(target, "name", function(super, ...) ... end)`. They are chains
the registry owns, so unloading removes exactly the hooks an addon added.

### 4.7 Addons

**Layout:** `addons/<id>/addon.toml`, Lua files, `qml/`, `icons/` and locale
files. Zip packages come later.

**Manifest.** Contributions are covered in 4.8.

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
permissions = []                  # For example "qml.trusted", "vfs.data".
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
- `arude.addons.get(id).exports`, the explicit way to share, which also implies load
  order.

#### Bundled addons and user copies

Parts of an application can ship as addons on the same public API as
third-party ones; amps is meant to build some of its features this way. This
is how WoW's own UI, VS Code's built-in extensions and Factorio's "base" mod
work. The application using its own API also exposes the API's gaps early.

**Locations,** in priority order:

1. **Development** (optional): a folder given on the command line.
2. **User:** a writable folder per user.
3. **Bundled:** shipped with the application and read-only. That may be an
   install folder, an APK, or Qt resources, through the VFS backends below.

**An addon in a higher location replaces one with the same id in a lower
one.**

- **Customise and reset.** "Customise" copies a bundled addon into the user
  folder for editing; "reset" deletes the copy. Nothing ever writes to the
  bundled location.
- **Updates.** A copy records what it was made from (`based_on`, written
  automatically on copy). When the application ships a newer bundled version,
  the addon manager says so and offers a reset or a comparison.

**Trust follows integrity, not location:**

- At build time the application computes a SHA-256 for every bundled addon
  file, with CMake's own `file(SHA256)`, and compiles the list into its
  binary.
- A bundled addon whose files match is trusted: its declared permissions are
  granted without asking.
- A modified copy, or tampered bundled files, are treated like any
  third-party addon, so editing a bundled addon can never gain rights.

**Split between the libraries:**

- **libarude** provides locations with origin and priority, override by id,
  and a trust hook that is asked about each addon.
- **The application** supplies its hash list to that hook.

#### Files: `arude.vfs`

Scripts never see a real path. Every path is virtual and starts with a mount
name, so escaping to the real file system is impossible by construction, and
the same script runs unchanged on every platform, an APK included. This is
why the API is called `vfs` and not `fs`: `fs` would suggest real paths, as
in Node.js or Python.

| Mount | Contents | Access |
| --- | --- | --- |
| `addon:` | The addon's own files: whatever `require` loads, icons, QML, locale files | Read-only, always |
| `data:` | A persistent folder per addon, under the user's data folder | Read and write with the `vfs.data` permission; size quota, 64 MiB by default |
| `cache:` | A folder per addon that the application may clear at any time | Same as `data:`, with its own quota |
| Host-defined, for example `music:` | Whatever the host mounts | Read-only or writable, each behind a permission of its own (`vfs.music`) |

```lua
local defaults = arude.vfs.read("addon:/defaults.toml")
arude.vfs.write("data:/history.txt", text)             -- Atomic: temporary file, then rename.
arude.vfs.append("data:/log.txt", line)
for _, entry in ipairs(arude.vfs.list("data:/")) do end  -- name, directory
local info = arude.vfs.info("data:/history.txt")        -- size, directory, modified
local file = arude.vfs.open("data:/big.bin", "w")       -- Streaming; closed on shutdown if forgotten.
local text = arude.tasks.await(arude.vfs.read_async("data:/big.txt"))  -- Large files, off the core thread.
```

- **Path rules make every valid path portable.** Only `/` as separator.
  These are refused: `..`, backslashes, drive letters, Windows reserved names
  (`CON`, `NUL`, …), and the characters `<>:"|?*`. Names that differ only in
  case collide on Windows and macOS, so they are refused everywhere.
- **The engine creates each mount's folder** and refuses to follow a symbolic
  link inside it.
- **Synchronous calls are capped at 1 MiB,** so one script cannot stall the
  core thread with a large read. Larger files go through the `_async`
  variants, which run on the `arude::exec` pool and are awaited in a task.
- **Open handles are recorded in the addon's ledger** and closed when the
  addon shuts down.
- **Saved variables and settings stay engine-owned,** apart from `data:`, so a
  script cannot corrupt its own stored state with a stray write.

**Backends.** Mounts are served by backends behind one interface. libarude
has a folder backend; libarudeqt adds a Qt resource backend for bundled
addons packed into the binary or an APK; zip packages come later as a third.

**Files outside the mounts:**

- **Chosen by the user.** `arude.ui.pick_open_file()` and `pick_save_file()`
  show a dialog and return an opaque handle that the `arude.vfs` functions
  and host functions accept; there is never a path string. The user's choice
  is the permission, as in a browser.
- **Taken by host functions.** A bound function that takes a path declares
  it with `.path_param(1, access::write)`. The engine then checks that the
  path is a virtual path the addon may use before the call. A host function
  can never be used to write anywhere.

**QML gets the same guard.** In restricted QML:

- `file://` outside the addon's own folder is blocked.
- `LocalStorage` and file dialogs are not on the allow-list.
- The application clears `QML_XHR_ALLOW_FILE_READ` and
  `QML_XHR_ALLOW_FILE_WRITE` before creating the QML engine.

**Scope.** This keeps scripts off the file system. It does not protect against
someone who can already edit files on the machine; that is the operating
system's job. The hash check above makes sure such edits cannot turn into
addon rights.

**Saved variables** are written through `arude::config` at unload and
shutdown. Only data is persisted: scalars and tables of them.

**Permissions:**

| Permission | Unlocks |
| --- | --- |
| `vfs.data` | The `data:` and `cache:` mounts. |
| `vfs.<mount>` | A host-defined mount, such as `vfs.music`. |
| `network` | Host-provided network helpers. |
| `debug_library` | The raw `debug` library; developer mode only. |
| `qml.trusted` | Unrestricted QML and the escape hatch to the app's QML tree. |
| `trusted` | Host functions marked protected. |

### 4.8 UI: contribution points

The application owns the places (slots), the layout, the window chrome and the
styling. Addons declare in the manifest what they contribute.

**Slots:** `main_menu`, `control_bar`, `playlist_item.context_menu`,
`video_overlay`, `status_bar`, `settings`, `notifications`, `dialogs`,
`command_palette`.

**Contribution types:**

1. **Commands**, the foundation: id, title and icon, implemented in Lua with
   `arude.commands.implement(id, fn)`. Menus, the control bar, keybindings and the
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

### 4.9 Debugger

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

### 4.10 Tooling

- **LuaLS stubs** are generated from the registry.
- **`examples/script/`** holds a sample host with two addons and a
  `.vscode/launch.json`.

### 4.11 Later pull request: remote calls and live watching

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
- **amps has a Qt Quick window of its own** (a prototype, December 2026):
  `amps_gui` owns the `QGuiApplication` and the `QQmlApplicationEngine`,
  needs Qt 6.8 or newer, and keeps Qt's headers out of everything else. So
  libarudeqt (phase 6) attaches to an engine the host already runs, rather
  than creating one, and takes Qt 6.8, the LTS release, as its floor too.
  amps' CI builds without Qt (`AMPS_GUI=OFF`); libarudeqt's CI cannot, so
  it has to install Qt.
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
  base_library_info.hpp   Application name, version, API level for arude.info.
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
    addon_locations.hpp    Development, user and bundled; override by id; trust hook.
  vfs/
    vfs.hpp                Mount table, path rules, quotas.
    vfs_backend.hpp        Interface; libarudeqt adds a Qt resource backend.
    folder_backend.hpp
  ui/
    commands.hpp           Command registry; also used later by the RPC.
    settings.hpp           Schema and storage.
    contributions.hpp      Validated contributions handed to the host.
  debug/
    debug_session.hpp      DAP logic, free of transport.
    dap_server.hpp         Asio; absent with ARUDE_NO_NET.
  generate_stubs.hpp      LuaLS stubs from a registry.
  detail/                  Allocator, hooks, LuaBridge3 glue, base library registration.
src/script/                Mirrors the above.
src/script/lib/            C++ base library parts: log.cpp, inspect.cpp, info.cpp, time.cpp, enum.cpp, ...
src/script/lua/            Embedded Lua: prelude.lua, table.lua, string.lua.
cmake/embed_lua.cmake      Turns src/script/lua/*.lua into a generated .cpp of strings.
support/template_file_header.lua
test/script/               Catch2, tag [script]; Lua fixtures in test/script/fixtures/.
examples/script/
```

The engine announces through a `signal_owner` bundle, named as the conventions
ask: `script_failed`, `addon_state_changed`, `addon_failed`, `command_added`.
`script_failed` rather than `script_error`, which as a member would clash
with the enum of that name.

---

## 7. Phases

Each phase is one pull request or a short series. Each keeps line coverage at
or above 95% and lands with its README section.

| # | Phase | Delivers | Exit criteria |
| --- | --- | --- | --- |
| 0 | **Build** (done) | CPM for Lua 5.5.1 as C++ and LuaBridge3; `ARUDE_NO_SCRIPT`; a smoke test | Green on every row of `build.yml`, and on tidy and coverage. An Android compile check is optional. |
| 1 | **Core state** (done) | Engine, core thread and mailbox, posting from any thread, GUI-dispatcher interface, sandbox, budgets, error routing, base library with embedded `prelude.lua`, `print`, VFS with the folder backend and the read-only `addon:` mount for `require` | Hostile-script suite (bytecode, `string.rep` bomb, endless loop, `io` access) fails safely. Posting from pool threads is clean under a thread sanitiser. |
| 2 | **Bindings and registry** (done) | `bind.hpp`, descriptors, enums, aggregates, `.deprecated()`, `.path_param()`, LuaLS stub writer, the base library moved onto the builder | Generated stubs pass LuaLS without diagnostics. |
| 3 | **Signals and callbacks** (done) | Signal binding with waiting by return type, `wait`, `coalesce` and timeouts, queries, script signals, hooks, tasks and timers, `await` on senders, `.async_function()`, error isolation | Tearing the engine down mid-emission is clean; a waiting signal times out while a script is stuck; a waiting emission on the GUI thread returns at once. |
| 4 | **Addons** (done) | Manifest, locations with override and trust hook, discovery, resolver, `data:` and `cache:` with quotas, environments, `init` / `tick` / `shutdown` with the tick scheduler, ledger, saved variables, permissions, load-on-demand, hot reload, commands, settings, contribution validation | The sample host loads two addons, reloads one, and nothing it registered survives. |
| 5 | **Debugger** (done; VS Code attach still to be tried by hand) | DAP session and Asio transport, VS Code attach, breakpoints, stepping, variables with getter expansion, evaluate, break on error | VS Code attaches to the sample host, stops in an addon and edits a bound value. |
| 6 | **libarudeqt** | Dispatcher, slots, model mirrors, Qt resource VFS backend, file dialog handles, restricted and trusted QML, `App.Addon` controls, generated settings, command palette, notifications, dialogs | A restricted addon cannot load outside files, reach the network, or hang the GUI. |
| 7 | **Tick driver** (later pull request) | Own timer sleeping until `next_due()`, or host-driven | Holds 1000 Hz when asked, and idles when no addon ticks. |
| 8 | **Remote and watch** (later pull request) | Interface for the owner's RPC, `watched<T>`, per-variable opt-in | — |
| 9 | **Later** | `when` conditions, zip packages, signed addons, localisation, profiler view | — |

---

### What phase 1 settled

- **API.** `context::create()` with `run()`, `evaluate()`, `file_system()`
  and `memory_used()`. `engine::start()` with `post()`, `call()`, `stop()`,
  `gui()` and `is_core_thread()`. The core thread is an
  `arude::exec::context` of one thread rather than a loop of its own.
- **Freezing came early.** The plan put read-only shared tables in phase 4.
  The prelude has to freeze `arude` anyway, and a read-only `arude` is
  worthless while `_G`, the library tables and `rawset` still reach the real
  ones. So phase 1 freezes all of it: `arude`, every library and the
  globals, `_G` as their proxy, the environment's and the strings'
  metatables hidden, and `rawset` refusing a frozen table. `arude.inspect`
  reads such views through `__pairs`, `__len` and `__index`.
- **Sandbox findings.** `__gc` is refused, because Lua runs finalizers with
  its hooks off. `warn` is removed. A timeout hook raises on every
  instruction once it has fired, or a `pcall` loop would outlast it.
- **Channels.** `print` logs on `lua` and engine failures on
  `arude.script`. `lua_addon.<addon_id>` and the per-addon rate limit
  arrive with addons in phase 4.
- **Not yet.** `arude.info` carries no libarude version, since the build
  defines none. Scripts have no `arude.vfs` API yet: phase 1 has the C++
  `vfs`, the folder backend and `require`, and the Lua API comes with
  `data:` and `cache:` in phase 4.

### What phase 2 settled

- **API.** `module(core, path)` and `module(core, path, object)` return a
  builder; `context::bindings()` is the registry, and
  `generate_stubs(registry)` writes the stubs. `context::state()` hands the
  builder the `lua_State`, which no other public header names.
- **Modules are sealed tables** whose members live in a record the script
  cannot reach. `pairs()` lists them through `__pairs`, with each property's
  current value, so `arude.inspect` and the debugger in phase 5 expand a
  module with nothing special. `getmetatable()` on a module gives `false`,
  where a frozen table gives `'read-only'`.
- **Lua's errors are C++ exceptions,** since Lua is compiled as C++: a
  pointer to a struct internal to Lua. Every C++ boundary catches `void*`
  first and rethrows it, then turns anything else into a Lua error carrying
  its `exception_report()`. Without that, Lua's own catch-all raises an error
  with no message.
- **The base library is bound through the builder** after the sandbox is
  prepared and before the prelude runs, outside protected mode: each step
  protects itself, and a C++ exception thrown through `lua_pcall` would lose
  its message. The prelude adds `arude.table` and `arude.string` through the
  table of `arude`'s members, which the context hands it, since `arude`
  refuses writes.
- **The parts written in Lua are described by their annotations.** The
  descriptors of `arude.table` and `arude.string` are read from the `---@`
  lines already in their source, rather than restated in C++. A
  `---@generic` type becomes `any`; parameter descriptions are not kept.
- **Stubs** pass LuaLS 3.19 with no diagnostics, and a script misusing the
  API gets the type, argument-count, undefined-field and deprecation
  diagnostics it should. LuaLS cannot mark a field read-only, so a property or field
  that cannot be written says so in its description. A type's methods are
  declared on a local in a `do ... end` block of its own, under the class
  annotation. `arude.error`, the error object a `std::expected` gives, is
  always declared.
- **Deprecation** warns once per element and context, on `lua`, naming the
  script line. The line is found by walking past C frames such as a module's
  `__index`; log records made through C functions now do the same.

### What phase 3 settled

- **Signals scripts see are Lua objects,** made by the embedded
  `signals.lua`, rather than the `signal_handle` and `connection_handle`
  userdata of section 4.5. Being Lua, they are collected with what refers to
  them and counted against the memory budget, and a script signal from
  `arude.signals.new()` and a bound one are the same thing. The C++ end of a
  bound signal holds the registry reference to its deliver function.
- **The mailbox is the way in.** A context on its own queues work posted
  from other threads until its owner calls `context::run_pending()`; an
  engine attaches its core thread. The bound signal's slot holds a
  `std::weak_ptr` to the mailbox and locks it per emission, which is what
  sigslot's tracking would do, and the `scoped_connection` is released after
  the mailbox closes and before `lua_close`. A closed mailbox forgets
  everything the engine attached, since a sender may still hold it when the
  engine has gone.
- **A timed-out sender has no answers,** rather than those that arrived so
  far: the answers are handed over only when the delivery finishes, so they
  never have two owners. The callbacks not yet called are skipped, and a
  warning names the signal on `lua`.
- **Every callback runs before the fold.** The signal's own collector folds
  the answers, so it has to give something convertible to R: `all_of`,
  `any_of`, `and_all`, `or_all` and `sum` do, `to_vector` and `last` are
  refused at compile time. A short-circuiting collector does not stop the
  Lua callbacks early. A callback returning nothing gives no answer; one
  returning a value of the wrong type is reported and left out. LuaBridge3
  reads any value as a `bool`, so truthiness counts there.
- **The GUI thread** calls no callbacks for a waiting signal: it logs an
  error and returns the fold of no answers. A void signal that does not wait
  is posted from the GUI thread as from any other.
- **Queries have no timeout.** The answer is sent from the context's thread
  once the callbacks have run, so a stuck script delays it by at most the
  time limit, plus whatever was queued ahead. A request the context drops as
  it goes is answered as if no callback had answered, so a GUI waiting on
  the answer is never left hanging. The collector is the template argument,
  `all_of` by default: `.query<arude::sigslot::sum>(...)`.
- **Arguments are copied, so views are refused** along with raw pointers,
  `const char*` included: a `std::string_view` or `std::span` copied for a
  delivery on another thread would dangle.
- **The engine's signals** live with its implementation, which does not move,
  so `engine::sigs()` forwards there rather than the engine deriving from
  `signal_owner`. `script_failed` carries what failed and the error, and
  hears of a posted task that throws as well as of script failures. A slot
  that throws is logged and goes no further.
- **Tasks and timers are written in Lua,** in `tasks.lua` and `timer.lua`,
  on one scheduler: a heap ordered by due time, then by the order things
  were scheduled. `run_due()` and `next_due()` are on the context rather than
  a tick scheduler of the engine, since a context on its own has tasks too;
  `next_due()` is not const, as it asks the Lua side. `run_due()` runs one
  item per call into Lua, so one that runs over the time limit costs the
  rest nothing, and what is scheduled during a run waits for the next.
  `context_options::clock` is new, so tests drive time; `arude.time.now()`
  reads the same clock. A task's coroutine only wakes for the scheduler's
  token, so a script resuming it by hand changes nothing. The objects
  `after()` and `every()` return are `arude.timer_handle`, since the module
  already has the name `arude.timer`.
- **Awaiting senders.** A module function returning a sender gives Lua an
  `arude.operation`, whose completion is posted through the mailbox, so a
  task resumes on the context's thread. The work runs in a `joining_scope`
  the context stops and joins after the mailbox closes and before the state
  does: work not yet started never runs, and the context waits for what is
  running. An operation that failed raises its error in the awaiting task,
  as text; one that was stopped raises "the operation was stopped". A member
  function of a bound type cannot return a sender yet.
- **Async functions** connect to the completion signal before calling the
  trigger, so an end the trigger announces at once is not missed. The
  handler runs on the emitting thread, and the slot claims the operation by
  disconnecting itself, which only one emission can do; the operation then
  finishes through the mailbox, as a sender's does. The handler sees only
  the emission, not the call, so calls waiting together are finished by the
  same emission. Telling them apart, by a token the trigger returns, waits
  for a host that needs it: emissions arriving before the token would have
  to be held back and replayed. The context keeps each call's connection,
  dropping the ended ones whenever the list has doubled, so a call costs
  nothing once its operation is done.
- **Hooks** chain on a table and a function name: the first hook puts a
  dispatcher in the function's place, and removing the last puts the
  function back, if the dispatcher is still there. Pre-hooks run in the
  order added, then the wrappers from the last added inwards around the
  function, then the post-hooks, which get the arguments rather than the
  results, as World of Warcraft's post-hooks do. A failing pre- or
  post-hook is reported and the call goes on; a failing wrapper is in the
  call's path, so its error reaches the caller. The lists are replaced
  rather than changed, so a call keeps the hooks it started with. A
  function assigned over a dispatcher starts a fresh chain, and the old
  hooks no longer run. Read-only tables, which is everything the host and
  arude provide, cannot be hooked: hooks are script-on-script. Which addon
  owns a hook joins in phase 4, so unloading one can remove its hooks.
- **Whole bundles bind.** reflect-cpp reflects an aggregate of non-copyable
  `sig` members through `rfl::to_view`, which only takes their addresses, so
  `.signals(bundle)` needs no list of names. A member already bound as a
  signal is skipped rather than refused, which is how one gets options.
- **Deprecated signals** warn when a script connects to one, as a function
  warns when called.
- **Stubs** declare a signal as `---@type arude.signal`, with the shape of its
  callbacks in its description, since LuaLS has no generic class to carry it.
  The module's `sigs` is documented as "The signals of" the module.

### What phase 4 settled

- **Discovery** takes an addon's folder name as its id, and a manifest
  naming another id is a problem rather than a rename. A broken copy in a
  higher location still shadows a good one below it, so editing an addon
  never silently falls back to the original.
- **Resolution** orders addons free to load together by id, so the order is
  the same on every machine. Names in `load_before`, `load_after` and
  `optional_dependencies` that are not there are passed over. A cycle fails
  every addon in it and names them all.
- **Ownership is dynamic, files are lexical.** Whose code is running lives
  in an owner box the ledger reads: callbacks, pre- and post-hooks, timers
  and tasks run as the addon that registered them, while a wrapper stands
  in for the function it wraps and so runs as its caller. Only Lua sets the
  owner; C++ clears it whenever an outermost call returns, so a call the
  time limit stops cannot leave it behind. What `require` and `load` reach
  is lexical instead: each addon's environment holds its own. What the
  host's own scripts register has no owner and lasts as long as the context.
- **The addon manager works on a context,** not the engine, so it is tested
  without a thread; an engine can own one later. A context has one at most,
  and a second is `script_error::in_use`. Its `sigs().state_changed`
  announces every change, `failure(id)` says why an addon failed, and the
  `discovered` state is never announced, since `start()` resolves at once.
- **Ticks are the manager's,** in C++, apart from the context's tasks and
  timers, so `addon:tick_rate()` takes effect at once and addons due
  together tick in load order. The host calls both `run_due()`s. Ten
  failing ticks in a row fail the addon.
- **Reloading and unloading take dependents along,** following hard
  dependencies only. A reload reads the Lua files again but not the
  manifest. Loading an addon loads what it depends on, but does not retry a
  dependency that failed; loading a failed addon itself does retry it.
- **Environments** read through the frozen globals, not the host scripts'
  environment, so an addon never sees the host's script globals. A required
  module is handed its name and `ns`. `arude.addons.get(id)` gives an
  initialised addon's id, name, version and `exports`, the module's
  `exports` field as it was after `init()`, unfrozen.
- **Saved variables** go to `<id>.toml` in a folder the host names, a
  single-part `arude::config` document with the values under `values`; the
  manager also keeps them in memory, so without a folder they still survive
  a reload. Only the environment's own fields are read. A sequence is saved
  as an array and a table with string keys as an object; anything else, a
  string that is not UTF-8, and tables nested 16 deep are left out and
  logged. A file that does not parse is logged and the addon starts afresh.
- **Files are per addon, and so is the shared `arude`.** An addon's
  environment holds an `arude` that reads through to the shared one but for
  `vfs`, and `_G` is the environment itself, so the shared `arude.vfs`, with
  every mount the host made, is out of reach. `vfs.lua` is loaded again for
  each addon over its own files, handed `error` and `type` as the prelude
  found them, since by then scripts may have changed their environment.
- **Permissions are asked for once,** at an addon's first load, so an
  addon loaded on demand never prompts until it is needed, and a reload
  keeps what was granted. A trusted addon has every permission it asks
  for; one that is not has those the host's grant hook allows, and none
  without a hook. `vfs.data` and `vfs.cache` give folders under the
  folders the host names, which are absent if it names none; `vfs.<name>`
  gives the host's mount of that name as the host made it. `addon:`,
  `data:` and `cache:` are always the addon's own, whatever the host has by
  those names.
- **Quotas count bytes in files,** walking the folder the first time a
  write needs the total and keeping count after. A write that would end
  past the quota is refused whole; one that shrinks a file goes through,
  so an addon over its quota, after the host lowered it, can make room.
- **A writable folder refuses names that differ only in case** from one
  already there, comparing ASCII letters, so a folder behaves the same on
  every platform. A replacing write goes through a temporary file renamed
  over the old one; an append writes in place.
- **arude.vfs returns failures and raises mistakes.** A missing file, a
  read-only mount, a full quota or more than 1 MiB in one call returns
  `nil` and an error; a path that breaks the rules, or names a mount the
  caller cannot reach, raises an error in the caller. A success returns its
  result alone, so `print()` shows no trailing `nil`.
- **Host functions taking a path use the caller's files.** `.path_param()`
  checks the path against `context::calling_file_system()`, the files of
  the addon whose code runs, which the function then reads or writes
  through. Whose code runs is the dynamic owner, so an addon's exported
  function, called by another addon, works with the caller's files.
- **Streaming and `_async` reads** wait for a later step; 1 MiB a call
  covers settings, histories and logs.
- **Commands are implemented once, by their own addon.** An addon may only
  implement a command its manifest declares, and only once while it is
  loaded; unloading forgets the implementation. `invoke(command)` takes no
  arguments yet; the RPC pull request can add them. It loads an addon that
  is resolved and waits to be asked for, but not one shut down or failed,
  whose menus are no longer offered.
- **Contributions are offered by addons resolved or initialised,** read
  through `contributions()` when `state_changed` fires, rather than through
  a signal of their own such as the `command_added` the engine section
  names.
- **Settings live on the addon handle,** as `addon.settings.<key>`, read-only,
  and `addon.sigs.settings_changed`, so a setting's key can never shadow the
  signal. The host changes them through `addon_manager::setting()`, which
  checks type and range and refuses with `script_error::invalid_value`; an
  integer is taken for a number. They are stored per addon in the same form
  as saved variables, read for every addon at start, so the settings page
  shows them before an addon loaded on demand runs. A stored value that no
  longer fits, after an update changed the schema, falls back to the
  default and is logged.
- **Contributions are checked across addons at start.** A menu entry or
  keybinding may name its own commands or a hard dependency's, which is
  then certain to be there; a menu entry or panel must name a slot the host
  lists, if it lists any. An addon failing either check fails with its
  dependents. Keys bound twice are the host's to settle, since the user may
  rebind them anyway.

### What phase 5 settled

- **The session is free of transport.** `debug_session` takes each request
  as JSON text and hands each message to a send function, so the tests
  drive it in process. `dap_server` carries it over TCP with DAP's
  Content-Length framing, on a thread of its own, listening on the loopback
  interface alone. Port 0 takes any free port. One client is served at a
  time, and a new one takes the old one's place, so a VS Code that lost its
  connection can attach again without the host restarting. It cannot
  listen on a port that is taken, and says so with a new error code,
  `script_error::network`.
- **`ARUDE_NO_NET` became a public definition,** like `ARUDE_NO_SCRIPT`, so
  that `arude/script.hpp` and the module leave the server out. Asio is
  linked privately; no header of ours includes it.
- **A held thread waits in the hook.** At a breakpoint, a step or a pause,
  the core thread waits inside the line hook, or inside the message handler
  for an error, and answers the requests that need Lua from there. Its
  call's deadline is suspended while it is held. What the debugger runs for
  the client, such as an expression, a condition or a getter, runs on a
  thread of its own under a one-second clock, so it can neither move the
  held thread nor hang it.
- **The line hook is on only while it is needed:** while there are
  breakpoints, a step, or a pause asked for.
- **Breakpoints are matched by file on disk,** through a new
  `vfs_backend::native_path()`, which the folder backend and the backends
  wrapping one answer. A script from a backend with no files on disk, such
  as Qt's resources, can be stopped in by stepping or by an error, but not
  given a breakpoint.
- **Scopes** are Locals, Upvalues, either Addon, an addon's environment, or
  Globals, and Shared: what the environment reads through to, the base
  library and the host's modules, so that a bound value such as
  `player.volume` can be found and edited. Modules and bound objects are expanded through their
  `__pairs` or LuaBridge3's property getters, and `setVariable` assigns as
  a script would, so a setter runs.
- **A hit condition** of a bare number stops from that hit on; `==`, `>`,
  `>=`, `<`, `<=` and `%` are taken as well. A condition or hit condition
  that fails stops, saying why on the debug console, so its author sees it
  rather than a breakpoint that silently never fires.
- **Break on error** is on by default and stops where an error is raised
  that reaches the context, before error isolation reports it. An error a
  script catches with `pcall` does not stop.
- **Output.** `print` and every log line reach the debug console, whatever
  the log level lets through, so a session sees the debug lines a release
  build drops.
- **Stepping is by line.** Returning to the caller on the same line stops
  nowhere, since Lua sends no line event for it. Stepping over a call that
  resumes a coroutine runs the coroutine through, until it yields or
  returns; a step begun in a coroutine that then yields or returns stops at
  the next line, wherever that is.
- **VS Code attach is untried.** The protocol is tested in process and over
  a socket, but VS Code itself has not been attached in this environment.
  `examples/script` has the host, `debug_host_example`, and the launch
  configuration; if `"type": "node"` with `debugServer` does not work in
  practice, the fallback the plan names, a minimal extension registering a
  debugger type, is next.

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
