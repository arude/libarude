# libarude

[![build](https://github.com/arude/libarude/actions/workflows/build.yml/badge.svg)](https://github.com/arude/libarude/actions/workflows/build.yml)
[![tidy](https://github.com/arude/libarude/actions/workflows/tidy.yml/badge.svg)](https://github.com/arude/libarude/actions/workflows/tidy.yml)
[![checks](https://github.com/arude/libarude/actions/workflows/checks.yml/badge.svg)](https://github.com/arude/libarude/actions/workflows/checks.yml)
[![coverage](https://codecov.io/gh/arude/libarude/graph/badge.svg)](https://codecov.io/gh/arude/libarude)
[![docs](https://github.com/arude/libarude/actions/workflows/docs.yml/badge.svg)](https://arude.github.io/libarude/)
[![lines of code](https://img.shields.io/badge/dynamic/json?url=https%3A%2F%2Farude.github.io%2Flibarude%2Floc.json&query=%24.SUM.code&label=lines%20of%20code)](https://arude.github.io/libarude/loc.html)
[![lines of test code](https://img.shields.io/badge/dynamic/json?url=https%3A%2F%2Farude.github.io%2Flibarude%2Floc-tests.json&query=%24.SUM.code&label=lines%20of%20test%20code)](https://arude.github.io/libarude/loc.html)
[![license](https://img.shields.io/badge/license-AGPL--3.0--or--later-blue)](LICENSING.md)

A utility and helper library for C++ projects.

> **Status: early.** The repository is being rebuilt from scratch. There is not
> much here yet.

## Configuration

`arude/config.hpp` keeps several independent sections in one TOML, JSON or XML
file. Each section is a plain aggregate with a version of its own, and a
program reads and writes only the sections it knows: every other section, and
the comments, stay as they are.

```cpp
#include "arude/config.hpp"

struct network_v1
{
  static constexpr auto version = std::uint32_t{1};
  std::uint16_t port = 0;
};

struct network_v2
{
  using previous_t = network_v1;
  static constexpr auto version = std::uint32_t{2};
  static auto upgrade(const network_v1& old) -> network_v2;

  std::uint16_t port = 0;
  std::string host;
};

auto file = arude::config::document::load("app.toml", arude::config::if_missing::create);
auto network = file.get_or_default<network_v2>("network"); // Upgrades version 1.
network.port = 8080;
file.set("network", network); // Only [network] changes.
file.save();                  // Back to app.toml: a temporary file, renamed over it.
```

```toml
# Owned by another program, and left alone.
[camera]
version = 5
mask = 0xff

[network]
version = 2
port = 8080
host = ""
```

- **Sections.** A section type is any aggregate with
  `static constexpr std::uint32_t version`; see `arude/config/section.hpp`.
  The version is written into the section as a field named `version`, so the
  type must not have a data member of that name.
- **Versions.** An upgradable type names the version before it as `previous_t`
  and converts from it with a static `upgrade()`. The chain can be as long as
  needed. `get()` throws if the stored version is newer than the type, or older
  than its chain reaches, and `set()` refuses to replace a newer section.
- **Writing for an older program.** A type that also converts back with a
  static `downgrade(const T&) -> previous_t` can be written as an older
  version on purpose: `file.set_as<network_v1>("network", network)` steps down
  the chain and stores version 1, replacing a section at any version up to
  the value's own. What the older version has no field for is lost, and comes
  back as `upgrade()` fills it in. An older program can never read a newer
  section by itself; the newer program has to write one it understands.
- **Fields.** Every field is required unless it is a `std::optional`. Enums are
  written by name.
- **One struct per file.** A document made, parsed or loaded with
  `part_mode::single` holds one struct, its `version` and fields at the top
  level, read and written by the members that take no section name:
  `file.get<network_v2>()`, `file.set(network)`. Calling a member of the other
  mode throws, rather than guessing what was meant.
- **Errors.** Every error is an `arude::config::exception_t` carrying a
  `config_error`: `not_found`, `io_error`, `invalid_payload`,
  `invalid_version`, `unsupported_format` or `wrong_part_mode`.
- **Without files.** `document::parse()` takes text or bytes, and
  `to_string()` and `to_bytes()` give them back, for storage that is not a
  file: an EEPROM, a network, a buffer. The document is the cache in between;
  rewriting a part with the value it holds changes no byte, so comparing
  `to_bytes()` with what was read says whether there is anything to write.
  `test/configuration/test_in_memory.cpp` shows such a connector.

What each format keeps when a section is rewritten:

| | TOML (toml11) | JSON (JsonCpp) | XML (pugixml) |
| --- | --- | --- | --- |
| Comments in untouched sections | Yes | Yes | Yes |
| Comments on keys kept in a rewritten section | Yes | Yes | Yes |
| Key order | Yes | No, sorted by name | Yes |
| Trailing comment position | Moves above its line | Yes | Not applicable |
| Comment at the end of a table or file | Lost | May move | Yes |
| Other | Dates, hex numbers, quote style | 15 significant digits | Attributes ignored |

Comments are not standard JSON, so other tools may reject a commented JSON
file. JSON writes a double with at most 15 significant digits, so a computed
value such as `0.1 + 0.2` reads back rounded; TOML and XML write every double
exactly. In XML, sections are children of the root element, fields are child
elements, and an array is an element whose children are all `<item>`.

What a format cannot hold, `set()` refuses with `invalid_payload` and leaves
the document as it was: an empty `std::optional` inside an array in TOML or
XML, a name XML cannot use as an element, and in every format an unsigned
value above the largest `std::int64_t`. `save()` through a symbolic link
writes the file it links to.

A file nested more than 32 levels deep is refused with `invalid_payload` when
it is parsed, so a hostile file cannot overflow the stack. A section is level
1, and each field or array element one level below what holds it. `set()`
refuses a section that would nest that deep, so a saved file always loads.
toml11 has no limit of its own, so a patch in `cmake/patches/` adds this one.

Not covered: locking between processes, so two processes saving the same file
can lose each other's changes; and nested section names.

### reflect-cpp

The struct conversion is reflect-cpp's, pinned at 0.27.1 in `CMakeLists.txt`,
with one patch in `cmake/patches/` that lets MSVC read a struct at all. Only
its reflection is used, through `rfl::Generic`: none of its formats is built.
`arude/config/detail/codec.hpp` derives a reader from `rfl::generic::Reader`
that range-checks integers and parses the text scalars of XML, so treat a
reflect-cpp upgrade as a change of its own and run the `[config]` tests.

## Signals and slots

`arude/sigslot.hpp` provides `arude::sigslot::sig`, a signal that calls its
connected slots in order.

```cpp
namespace ss = arude::sigslot;

ss::sig<void(int)> changed;
const auto scoped = ss::scoped_connection{changed.connect([](int value) -> void { std::println("{}", value); })};
changed(42);

ss::sig<int(int)> asked;                         // Emitting returns a std::vector of every answer.
ss::sig<bool(), ss::all_of, ss::single_thread> vetoed; // A collector and a thread policy of one's choosing.
```

- **Threads.** `multi_thread` is the default; `ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT`
  switches it. No lock is held while a slot runs, so a slot may connect,
  disconnect, emit again or destroy the signal.
- **Connections.** `connect()` returns a `connection`, which stays valid after
  the signal moves or goes away. `scoped_connection` and `scoped_block` tie a
  connection or a block to a scope, and blocks nest.
- **Results.** A collector decides what emitting returns: `to_vector` by
  default, `discard` for a void signal, and `last`, `sum`, `all_of`, `any_of`,
  `and_all` and `or_all` besides.
- **Order and lifetime.** `connect()` takes a `group{n}`, `at_front` or
  `at_back`, and `std::weak_ptr` or `std::shared_ptr` objects to track: a slot
  whose tracked object has gone is disconnected, and one that is running keeps
  it alive. A member function is called on the first tracked object.

## SQLite

`arude/sqlite.hpp` wraps [SQLiteCpp](https://github.com/SRombauts/SQLiteCpp)
and the SQLite it bundles. It is opt-in: configure with
`-DARUDE_ENABLE_SQLITE=ON`, and the build then defines `ARUDE_ENABLE_SQLITE`
for its consumers.

```cpp
#include "arude/sqlite.hpp"

auto db = arude::sqlite::database::open("app.db");
db.execute("CREATE TABLE IF NOT EXISTS person (name TEXT NOT NULL, email TEXT)");

auto work = db.begin(); // Rolls back unless committed.
auto insert = db.prepare("INSERT INTO person VALUES (?, ?)");
insert.bind(1, "Ada").bind(2, std::nullopt).execute(); // Ready to run again.
insert.bind(1, "Grace").bind(2, "grace@example.org").execute();
work.commit();

auto query = db.prepare("SELECT name, email FROM person WHERE name LIKE :pattern");
query.bind(":pattern", "%a%");
while(query.step())
{
  const auto [name, email] = query.row<std::string, std::optional<std::string>>();
}
```

- **Types.** Parameters bind from integers, `bool`, `float`, `double`,
  anything that converts to `std::string_view`, contiguous ranges of
  `std::byte`, and `std::optional` of those for NULL. Columns read back as the
  same, checked: a NULL read into anything but an optional, a TEXT read as a
  number, or a value too big for the type asked for is an error, not a
  conversion.
- **Errors.** Everything throws `arude::sqlite::exception_t`, whose `data()`
  is a `sqlite_error` — `constraint`, `busy`, `invalid_sql` and so on — and
  whose message keeps SQLite's text, its extended result code, and the
  caller's line.
- **Savepoints.** `db.begin_savepoint("name")` nests, inside a transaction or
  another savepoint, and rolls back unless released.
- **Backup.** `db.backup_to(path)` copies the whole database into a file,
  which is also how an in-memory database is saved.
- **Columns by name.** `get<T>()` and `is_null()` take a column's name as well
  as its index.
- **Lifetime.** A database must outlive its statements, transactions and
  savepoints; moving it is fine. A database is used from one thread at a time.

SQLiteCpp and SQLite are compiled into libarude and no header includes either.

## Scripting

`arude/script.hpp` runs Lua 5.5 scripts in a sandbox, for applications that
want to be extended the way games are by addons. It is built unless the
build declines it with `-DARUDE_NO_SCRIPT=ON`. The design, and what is still
to come (the Qt half, in libarudeqt), is in
[docs/script-plan.md](docs/script-plan.md).

```cpp
#include "arude/script.hpp"

auto lua = arude::script::engine::start(); // The core Lua state, on a thread of its own.
lua.post([](arude::script::context& core) -> void { core.run("greeting = 'hello'", "setup"); });
const auto greeting = lua.call([](arude::script::context& core) -> std::string { return core.evaluate("greeting"); });
// greeting == "\"hello\"", written the way arude.inspect writes values.
```

```lua
arude.log.info("player", "Loaded %d files", count) -- Formatted only if info is logged.
local copy = arude.table.deep_copy(settings)
local parts = arude.string.split("a,b,c", ",")
local ok, err = xpcall(risky, arude.traceback)
local helpers = require("util.helpers")             -- From the addon: mount.
```

- **Sandbox.** Scripts get the base functions, coroutine, string, table,
  math, utf8 and an `os` that only tells the time. There is no io, debug or
  package; `load` accepts text, never bytecode; and `setmetatable` refuses
  `__gc`, since Lua runs finalizers with its hooks off and no time limit could
  stop one.
- **Budgets.** A context counts the memory Lua holds against a limit, 64 MiB
  by default, and stops a call that runs longer than its time limit, 1000 ms
  by default, with "script ran too long". A script that catches that error
  with `pcall` or in a coroutine is unwound regardless.
- **Shared and private.** Everything scripts share is read-only: `arude`,
  the libraries and the globals, with `_G` as their read-only view. What a
  script writes stays in its own environment.
- **Base library.** The module `arude`: `log`, `inspect`, `info`, `time`,
  `traceback`, `enum`, `table`, `string`, `signals`, `tasks`, `timer`,
  `hooks`, `addons`, `commands` and `vfs`. `print` writes to the log on the
  channel `lua`. `table`, `string` and the framework services are written in
  Lua and compiled into libarude as strings by `cmake/embed_lua.cmake`, so
  nothing is installed beside an application.
- **Files.** Scripts reach files only through virtual paths, a mount name
  and a path inside it: `addon:/icons/play.svg`. `arude::script::vfs` checks
  them against rules that make a valid path valid on every platform, and
  `folder_backend` serves a folder without following symbolic links.
  `require` loads modules from the `addon:` mount. `folder_access::read_write`
  lets scripts write to a folder, and `quota_backend` caps what it may hold.
  Scripts reach files through `arude.vfs`: `read`, `write`, `append`, `list`,
  `info`, `exists` and `remove`, at most 1 MiB a call, with a failure
  returned as `nil` and an error.
- **Tasks and timers.** `arude.tasks.spawn(fn)` runs a coroutine that can
  `arude.tasks.wait(seconds)` without holding anything up, and
  `arude.timer.after()` and `every()` call a function later. They run when
  the host calls `context::run_due(now)`, which can sleep until `next_due()`
  in between; `context_options::clock` gives tests a clock of their own.
- **Hooks.** `arude.hooks.pre(t, "name", fn)` and `post()` run `fn` with a
  script function's arguments before or after it, reporting rather than
  raising its errors; `wrap(t, "name", function(super, ...) end)` takes the
  function's place and calls on through `super`. `hook:remove()` takes one
  away, and the function is put back with the last. What the host binds is
  read-only, and cannot be hooked.
- **Addons.** `discover_addons()` finds addons, a folder each with an
  `addon.toml`, in bundled, user and development locations, a higher one
  replacing a lower. An `addon_manager` puts them in load order and loads
  each in an environment of its own: its entry file returns a module whose
  `init()`, `tick(dt)` and `shutdown()` it calls, ticks from its
  `run_due(now)` at each addon's own rate, and reloads or unloads one with
  what depends on it. What an addon connected, hooked, spawned or started is
  released when it goes, whether or not its `shutdown()` saw to it. The
  globals its manifest lists as `saved_variables` are kept between runs, in
  a folder `addon_manager_options` names. `contributions()` lists the
  commands, menus, keys, settings and panels addons declare, and
  `invoke(command)` runs a command an addon implemented with
  `arude.commands.implement()`, loading the addon first if it waits to be
  asked for. `setting(id, key, value)` changes a setting the manifest
  declares, checked against its type and range and stored; the addon reads
  it in `addon.settings` and hears of it through
  `addon.sigs.settings_changed`.
  `examples/script` is a host running two addons and reloading one.
- **Debugging.** `dap_server::listen(engine)` lets VS Code attach on port
  4711, through `"debugServer": 4711` in a launch configuration, with no
  extension; it listens on the loopback interface alone. Breakpoints take
  conditions, hit counts and log messages, and stepping goes in, over and
  out. The client sees each frame's locals, upvalues and globals, the
  modules every script shares, and bound objects through their getters; it
  evaluates expressions in a frame, and
  assigns variables, a bound object's through its setter. Scripts stop
  where an error is raised that they do not catch, and `print` and every log
  line reach the debug console. A breakpoint holds the core thread, and the
  call's time limit with it, until the client goes on; the GUI thread never
  waits for it. Breakpoints are matched by file on disk, so they work for
  scripts from a folder. `debug_session` is the same without the socket,
  for a transport of the host's own; with `-DARUDE_NO_NET=ON`, which
  declines Asio, it is all there is.
- **Threads.** An engine runs its context on one thread. `post()` queues work
  from any thread; `call()` waits for a result, for at most 1000 ms by
  default, and refuses on the GUI thread the host names through a
  `gui_dispatcher`, which must never wait.
- **Errors.** Everything throws `arude::script::exception_t`, whose `data()`
  is a `script_error`: `syntax`, `runtime`, `memory`, `timeout`,
  `invalid_path`, `not_found`, `io_error`, `would_block`, `stopped`,
  `invalid_manifest`, `in_use`, `read_only`, `over_quota`, `too_large`,
  `invalid_value` or `network`.
  Runtime errors carry Lua's traceback. A failure the engine isolates, such
  as a script callback raising an error or a posted task throwing, is logged
  and announced through `engine.sigs().script_failed`.

Lua is compiled into libarude, as C++, so that a Lua error unwinds the C++
frames it crosses. Only `arude/script/bind.hpp` includes it.

### Binding C++ into Lua

`arude/script/bind.hpp` binds a host's own C++, through LuaBridge3, into
modules scripts see as read-only tables. Each binding is recorded in the
context's `registry`, which `generate_stubs()` turns into Lua Language Server
stubs, so addon authors get completion and type checks:

```cpp
#include "arude/script/bind.hpp"

arude::script::module(core, "player", player)
  .function("seek", &mpv_player::seek).doc("Seeks to an absolute position.").params("seconds")
  .property("volume", &mpv_player::volume, &mpv_player::set_volume).doc("0 to 100.")
  .enumeration<loop_mode>("loop_mode")   // Names from magic_enum; checked when they come back.
  .aggregate<track_info>("track_info")   // Copied as a table, fields from reflect-cpp.
  .type<playlist_item>("playlist_item", [](auto& type) -> void {
    type.property("title", &playlist_item::title).doc("Shown in the playlist.");
  });
const auto stubs = arude::script::generate_stubs(core.bindings()); // For a .lua file in the workspace.
```

- **Modules** are empty tables that find their members through metamethods,
  so a script can neither overwrite a bound function nor `rawset` past it,
  and `pairs()` lists members with their current values.
- **Results.** A function returning `std::expected` gives Lua the value, or
  `nil` and an error object `{code, message}`. A raw pointer cannot be
  returned, since a script could keep it past the object's life; a type
  Lua cannot hold is refused when it is bound.
- **Exceptions** a bound function throws become Lua errors carrying their
  `arude::exception_report()`.
- **Work elsewhere.** A function returning an `arude::exec` sender gives Lua
  an `arude.operation`, which a task waits for with
  `arude.tasks.await(op)`: it returns the sender's values, or raises its
  error. The work runs in a scope the context stops and joins as it goes.
  Where the host announces an end on a signal instead,
  `.async_function(name, trigger, completion, handler)` gives the same
  `arude.operation`: the trigger starts the work, and the handler says which
  emission of `completion` finishes it, and with what.
- **Deprecation.** `.deprecated(level, "replacement")` marks an element in
  the stubs, and its first use warns on the channel `lua`.
- **Paths.** `.path_param(index, access)` checks an argument is a virtual
  path the function may use before it is called.
- **Signals.** `.signal(name, sig)` puts an `arude::sigslot::sig` in the
  module's `sigs`, where scripts connect callbacks to it:
  `player.sigs.file_loaded:connect(function(path) ... end)`.
  `.signals(player.sigs())` binds a whole bundle under its members' names. The callbacks
  run on the context's thread with copies of the arguments. A void signal
  emitted elsewhere posts them and returns, keeping only the latest pending
  emission with `coalesce`; with `wait`, or with a result, the sender waits
  for at most a timeout, 1000 ms by default, and a result is folded from the
  callbacks' answers with the signal's own collector. A waiting signal
  emitted on the GUI thread does not wait, and calls no callbacks; the GUI
  asks with `.query(name, request, answer)` instead, whose answer comes back
  on a signal of its own, posted to the GUI thread. Scripts
  make signals of their own with `arude.signals.new()`, and emit a host's
  only where it is bound with `emittable`.

## Watching directory trees

`arude/fs.hpp` provides `arude::fs::watch`, which reports every entry of the
trees it watches when it starts, and then what is created, removed, modified
and moved.

```cpp
auto ctx = arude::exec::context{4};
const auto roots = std::array{
  arude::fs::scan_root{"/srv/media/movies", {"*.part", ".grab/"}},
  arude::fs::scan_root{"/srv/media/shows", {"@eaDir", "/incoming"}},
};
auto media = arude::fs::watch<arude::exec::source_ref<arude::exec::context>>{
  roots, {}, arude::exec::source_ref{ctx}};

const auto connection = arude::sigslot::scoped_connection{media.sigs().changed.connect(
  [](const std::span<const arude::fs::change> changes) -> void { catalogue(changes); })};
media.start();
```

- **What it watches.** Any range of `scan_root`s, each a base directory with
  excludes in the style of a `.gitignore` (`*.part`, `cache/`, `/incoming`,
  `**/@eaDir`) and an optional filter. An excluded directory is not read at
  all. A root may lie in a part another excludes, so a tree of check boxes
  maps onto roots directly: each checked directory whose parent is not
  checked is a root, and each unchecked directory beneath a root is one of
  its excludes. Paths in the listing and the changes are full paths, so a
  move from one root to another is reported as a move.
- **How changes are found.** As git finds them in a working tree: a scan
  reads every entry's type, size, modification time and identity (device and
  inode, or volume and file ID on Windows) and compares them with what it
  read before. An entry gone from one path and present at another with the
  same identity is a move. Contents are not read, so a rewrite that keeps
  both size and modification time goes unnoticed.
- **When it scans.** Everything once when it starts. After that, the
  operating system says which directories changed (inotify on Linux,
  FSEvents on macOS, `ReadDirectoryChangesW` on Windows), and only those are
  read again, along with anything new in them; what it says about excluded
  parts is ignored. A full scan follows a notification that changes were
  lost. Full scans at intervals are off by default: `recheck_interval` turns
  them on as a safety net, and `poll_interval` for when notifications are
  off or failing, as when inotify runs out of watches. `rescan()` scans
  everything now; `rescan(paths)` scans only those paths, and leaves out
  what the excludes leave out. Scans never overlap, and requests made during
  one are folded into the next.
- **Where the work runs.** On schedulers from an injected source, one task per
  directory: the process-wide context by default, a `source_ref` to a context
  or pool, or a `strand_source` to cap how many directories are read at once.
  Parallel reads help on an SSD, a network share or a warm cache, where the
  time goes on waiting for metadata; a spinning disk may prefer a low limit.
- **Across runs.** `start()` takes a listing kept from an earlier run, so the
  first scan reports what changed while nobody was watching rather than
  everything there. `scan()` and `diff()` do the same without a watch. All of
  it, the watch included, is exported by the `arude` module.
- **What else is left out.** Symbolic links are reported but never followed.
  A directory that cannot be read is reported through `scan_failed`, and
  what was beneath it is kept as it was.

## Networking

`arude/net.hpp` carries messages between two programs over standalone Asio, in
two layers. [docs/com_prot.md](docs/com_prot.md) specifies the protocol.

```cpp
namespace an = arude::net;

// A client: connect, handle replies, send a request that must not run late.
auto client = an::com_prot{context.get_executor()};
client.on_message(msg::reply, [](an::received_message m) -> void { use(m.body); });
client.connect(an::socket_io::connect_tcp(context.get_executor(), "controller", "7000"));
client.send(msg::move, encode(target), {.channel = 0, .ttl = std::chrono::seconds{2}});

// A service: every accepted socket, TCP or local, goes to the host.
auto host = an::com_host{context.get_executor()};
std::ignore = host.sigs().on_session_opened.connect(
  [](const std::shared_ptr<an::com_prot>& session) -> void { install_handlers(*session); });
host.accept(std::make_unique<an::socket_io>(std::move(accepted_socket)));
```

- **Transports.** `com_io` is a byte stream to one peer, with a blocking half
  for a one-shot tool and an asynchronous half for a service, both meeting
  Asio's stream requirements. `socket_io` covers TCP and local sockets as one
  type; `memory_io` links two components in one process, and is what the tests
  run over. `threaded_io` carries a device whose library only blocks, a USB
  pipe through libusb or an FTDI chip through D2XX, as
  [docs/blocking_device.md](docs/blocking_device.md) describes.
- **Testing and simulation.** `com_bridge` forwards between two transports,
  and per direction adds latency, jitter, a line rate, fragmentation or bit
  errors, holds the bytes as a stalled link would, or drops them as a pulled
  cable would. `com_bridge::make_pair()` gives two in-memory ends with a bridge
  between them; between two sockets it is a proxy that watches the traffic.
- **Messages.** An id names the handler, and one of eight channels the
  priority: a large transfer on a low channel never holds up a command on a
  high one. A message may carry a deadline, so a command delayed by an outage
  is dropped rather than run late. A channel may keep only the newest message
  of each id.
- **Sessions.** Keepalives find a silent peer in a few seconds. With resume,
  a lost link suspends the session: the client reconnects within a grace
  period, both sides replay what was not acknowledged, and nothing is lost or
  delivered twice. `com_host` routes a reconnecting client to its session even
  while it still looks connected, so a vanished client never leaves the host
  "in use".
- **Threads.** Only `threaded_io` starts threads, one per direction for its
  device's blocking calls. Everything else runs as a strand over the executor
  given, and handlers run one at a time on a handler executor of the caller's
  choosing.

## Building

Requires CMake 4.2 or newer, Ninja, and a C++23-capable compiler — Clang 21 is
what the project is developed against. The first configure downloads
[magic_enum](https://github.com/Neargye/magic_enum),
[spdlog](https://github.com/gabime/spdlog),
[utfcpp](https://github.com/nemtrif/utfcpp),
[reflect-cpp](https://github.com/getml/reflect-cpp),
[toml11](https://github.com/ToruNiina/toml11),
[pugixml](https://github.com/zeux/pugixml),
[JsonCpp](https://github.com/open-source-parsers/jsoncpp),
[standalone Asio](https://github.com/chriskohlhoff/asio),
[Lua](https://www.lua.org), [LuaBridge3](https://github.com/kunitoki/LuaBridge3)
and Catch2 through [CPM](https://github.com/cpm-cmake/CPM.cmake), so it needs
network access; later ones do not. `-DARUDE_NO_CONFIG=ON` skips reflect-cpp,
toml11, pugixml and JsonCpp, `-DARUDE_NO_NET=ON` skips Asio, and
`-DARUDE_NO_SCRIPT=ON` skips Lua and LuaBridge3. Scripting needs the
configuration support, so `ARUDE_NO_CONFIG` must come with `ARUDE_NO_SCRIPT`.
SQLiteCpp is fetched only with `-DARUDE_ENABLE_SQLITE=ON`.

Of those, only Catch2 is test-only. magic_enum, spdlog, reflect-cpp, toml11,
pugixml and JsonCpp are MIT licensed, and the last four come with the
configuration support. toml11, pugixml and JsonCpp are compiled into libarude
and no header includes them, as with spdlog below. magic_enum and reflect-cpp
are part of the library's interface, so a consumer of the enum helpers or of
`arude/config.hpp` gets their headers on its include path. spdlog is not: it
is the back end behind the logging, compiled into libarude and linked into a
consumer, but no header of libarude includes it, so a consumer never sees its
headers or its compile definitions. Its symbols are still in the link, so a
consumer cannot link a second spdlog library beside it.

utfcpp converts between UTF-8, UTF-16 and UTF-32 and validates them, and is
under the Boost Software License. It is header-only and part of the library's
interface: libarude adds nothing over it, so a consumer gets its headers on its
include path and calls it directly. It is fetched whatever the options say,
because TagLib, which the planned media metadata support is to use, needs it
to build, and finds this copy rather than a submodule of its own.

SQLiteCpp is MIT licensed, and the SQLite amalgamation it bundles is in the
public domain. Both are compiled into libarude behind `src/sqlite`, as spdlog
is, so a consumer never sees their headers but cannot link a second SQLite
beside them.

Asio is the standalone release, not Boost's, and nothing of Boost is fetched.
It is under the Boost Software License. It is part of the library's interface,
like magic_enum: `arude/net/` is built on it and its headers include Asio's, so
a consumer gets them on its include path. It comes as the `libarude_net_asio`
target, which carries its headers, `ASIO_STANDALONE`, `ASIO_NO_DEPRECATED` and
the threading library, and which the library links publicly. The script
debugger's `dap_server` is built on it as well.

Lua 5.5.1 and LuaBridge3 are MIT licensed, and are what the scripting in
`arude/script/` is built on. Lua is the `libarude_script_lua` static
library, and `libarude_script_luabridge` adds LuaBridge3's headers to it.
libarude links `libarude_script_luabridge` publicly, because
`arude/script/bind.hpp` includes both; no other header of libarude does.
Lua is compiled as C++, so that a Lua error unwinds
the C++ frames it crosses instead of jumping over them. Its symbols are
therefore C++ names: a C Lua elsewhere in the same process cannot clash with
them, and no Lua module compiled as C can be loaded against them. Include
`lua.h`, `lauxlib.h` and `lualib.h`, never `lua.hpp`, which declares them
`extern "C"`. LuaBridge3 is pinned to a release candidate, as it has had no
final release since 2022.

spdlog formats through `std::format`, not through fmt. Nothing of fmt is
compiled or included, and no fmt package is fetched; the bundled copy still
arrives unused inside spdlog's own download, which is where it lives.

```sh
cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Debug
cmake --build build
```

In-source builds are rejected, so configure into a separate directory. `build/`
and `build-*/` are gitignored.

### Running the tests

```sh
ctest --test-dir build --output-on-failure
```

Each scenario is registered with CTest individually. The test binary can also
be run directly, which gives Catch2's own filtering and reporting:

```sh
./build/libarude_test                 # Everything.
./build/libarude_test "[hello_world]" # One tag.
./build/libarude_test --list-tests    # What is available.
```

### Measuring coverage

libarude keeps its line coverage at 95% or above. The coverage workflow
measures it with GCC and [gcovr](https://gcovr.com); to do the same locally:

```sh
cmake -S . -B build-coverage -G Ninja -DCMAKE_CXX_COMPILER=g++ \
  -DCMAKE_BUILD_TYPE=Debug -DARUDE_ENABLE_COVERAGE=ON -DARUDE_BUILD_BENCHMARKS=OFF
cmake --build build-coverage
ctest --test-dir build-coverage
gcovr --root . --exclude '.*/_deps/.*' --exclude 'test/.*' --exclude 'benchmark/.*' \
  --merge-lines --print-summary --txt build-coverage/coverage.txt build-coverage
```

`--merge-lines` counts a line once, covered if any template instance ran it.
Codecov's figure is lower than gcovr's because it also marks down a line whose
branches were not all taken, which with GCC includes the hidden exception
edges of most calls; the 95% is gcovr's line figure.

Some lines are fine to leave uncovered: a `catch(...)` that only runs if
logging or formatting itself throws, code that ends the process (gcov never
writes its data), defensive checks an earlier check makes unreachable, and
lines gcov attributes to the wrong line number.

### Running the benchmarks

Benchmarks use [Google Benchmark](https://github.com/google/benchmark) and build
into their own binary. Configure as `Release` — timings from a `Debug` build are
not worth reading:

```sh
cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/libarude_benchmark
```

```sh
./build/libarude_benchmark --benchmark_filter=hello   # A subset.
./build/libarude_benchmark --benchmark_min_time=0.05s # Finish sooner.
```

A `CPU scaling is enabled` warning means the governor is free to change clock
speed mid-run; results will be noisy.

### Options

| Option | Default | Effect |
| --- | --- | --- |
| `ARUDE_CXX_STANDARD` | `26`, or `23` if the compiler cannot do 26 | Language standard |
| `BUILD_TESTING` | `ON` | `OFF` skips the Catch2 download and the test target |
| `ARUDE_BUILD_BENCHMARKS` | `ON` | `OFF` skips the Google Benchmark download and its target |
| `ARUDE_NO_CONFIG` | `OFF` | `ON` skips the reflect-cpp, toml11, pugixml and JsonCpp downloads, and with them `arude/config.hpp` |
| `ARUDE_NO_NET` | `OFF` | `ON` skips the standalone Asio download, its `libarude_net_asio` target, and with them `arude/net/` and the script debugger's `dap_server` |
| `ARUDE_NO_SCRIPT` | `OFF` | `ON` skips the Lua and LuaBridge3 downloads, their `libarude_script_lua` and `libarude_script_luabridge` targets, and with them `arude/script.hpp`. Required with `ARUDE_NO_CONFIG` |
| `ARUDE_ENABLE_SQLITE` | `OFF` | `ON` fetches SQLiteCpp, compiles it and the SQLite it bundles into libarude, and makes `arude/sqlite.hpp` available |
| `ARUDE_BUILD_CONFIG_EXAMPLES` | `OFF` | `ON` builds `examples/config`: a TOML file, XML in memory, and an https:// address. The last fetches Asio and needs OpenSSL 3 installed, and is left out without it |
| `ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT` | `OFF` | `ON` makes `arude::sigslot::sig` single-threaded where no thread policy is named. The library and everything linking it must agree, and a mismatch fails to link |
| `ARUDE_ENABLE_COVERAGE` | `OFF` | Adds `--coverage` instrumentation, for the coverage job |
| `CMAKE_BUILD_TYPE` | — | `Debug` or `Release` |

### Documentation

Doxygen alone produces the full HTML site — no other tooling required:

```sh
doxygen
xdg-open docs/html/index.html
```

Graphviz is optional. With it you additionally get inheritance and dependency
diagrams; without it everything else is unchanged.

Undocumented public API is written to `docs/warnings.log` rather than stopping
the run, so the site is produced either way. The log is advisory locally, as
clang-tidy's warnings are; CI fails the docs job when it is not empty, which
holds the baseline at zero. The site is uploaded as an artifact on every push,
including when that check fails, and published to
[GitHub Pages](https://arude.github.io/libarude/) from `master` once it passes.

The published site has a [lines-of-code page](https://arude.github.io/libarude/loc.html),
which the README badges read. It counts C++ only: the library and its examples
make the headline number, and test code is a number of its own, never included
in it. Benchmarks are not counted. To reproduce the two numbers locally with
[cloc](https://github.com/AlDanial/cloc):

```sh
cloc --force-lang=C++,cppm --include-lang='C++,C/C++ Header' include src examples
cloc --force-lang=C++,cppm --include-lang='C++,C/C++ Header' test
```

### Static analysis

`.clang-tidy` requires clang-tidy 23 and a compilation database, which the
build always generates:

```sh
clang-tidy -p build $(git ls-files 'src/*.cpp' 'test/*.cpp' 'benchmark/*.cpp')
```

Warnings are advisory locally; CI adds `--warnings-as-errors='*'`. Mechanical
findings can be applied with `--fix`, though the result is worth reading before
committing. Suppress a justified exception in place with `// NOLINT(check-name)`
rather than loosening the config.

### Formatting

`.clang-format` is authoritative and requires clang-format 23 or newer:

```sh
clang-format -i $(git ls-files --cached --others --exclude-standard '*.hpp' '*.cpp')
```

`--others` includes files that are not committed yet; plain `git ls-files`
would silently skip them.

## License

libarude is dual licensed.

**Open source use — GNU AGPLv3.** By default libarude is available under the
GNU Affero General Public License, version 3 or later. See [LICENSE](LICENSE)
for the full terms. The AGPL permits commercial use, but it is strongly
copyleft: if you distribute software built on libarude, **or** make it available
to users over a network, you must release the complete corresponding source of
that software under the AGPL as well.

**Proprietary use — MIT, by arrangement.** If the AGPL's copyleft does not suit
your project, I can grant you the same code under the MIT license instead. This
is not a standing offer to the public — it is negotiated per licensee, in
exchange for conditions or compensation. What I ask for varies: it might be a
payment, code sharing, an honourable mention, or nothing at all.

To discuss terms, contact **adrian@mav.ch**.

See [LICENSING.md](LICENSING.md) for how the two options relate.

## Contributing

Contributions are welcome. Because libarude is also offered under a second,
non-AGPL license, I need to remain able to license the whole work under those
alternative terms — which is only possible if I hold or control the rights to
all of it.

By submitting a contribution you therefore agree that:

1. Your contribution is licensed to the public under the AGPLv3, and
2. You grant me a perpetual, worldwide, irrevocable, royalty-free right to also
   license your contribution under other terms, including the MIT license.

You keep the copyright to your own work; this is a grant of permission, not a
transfer of ownership. If you are not able to make that grant — for example
because your employer owns the code — please say so before opening a pull
request so we can find another way.

## Copyright

Copyright © 2026 Adrian Rudin (arude).
