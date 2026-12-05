# libarude

[![build](https://github.com/arude/libarude/actions/workflows/build.yml/badge.svg)](https://github.com/arude/libarude/actions/workflows/build.yml)
[![tidy](https://github.com/arude/libarude/actions/workflows/tidy.yml/badge.svg)](https://github.com/arude/libarude/actions/workflows/tidy.yml)
[![checks](https://github.com/arude/libarude/actions/workflows/checks.yml/badge.svg)](https://github.com/arude/libarude/actions/workflows/checks.yml)
[![coverage](https://codecov.io/gh/arude/libarude/graph/badge.svg)](https://codecov.io/gh/arude/libarude)
[![license](https://img.shields.io/badge/license-AGPL--3.0--or--later-blue)](LICENSING.md)

A utility and helper library for C++ projects.

> **Status: early.** The repository is being rebuilt from scratch. There is not
> much here yet.

## Configuration

`arude/config.hpp` keeps a C++ struct in a TOML file. The struct is a plain
aggregate that states its version once, as `config_version`; a member wrapped
in `arude::config::versioned<>` is versioned on its own.

```cpp
#include "arude/config.hpp"

struct network_config
{
  static constexpr auto config_version = arude::config::version_t{1};
  std::string host = "localhost";
  std::uint16_t port = 8080;
};

struct app_config
{
  static constexpr auto config_version = arude::config::version_t{1};
  std::string name = "demo";
  std::chrono::sys_seconds started{};
  arude::config::versioned<network_config> network;
};

auto file = arude::config::config_file<app_config, arude::config::transport_file>{
  arude::config::transport_file{"app.toml"}};

file.load();                                      // One read, one parse, the whole struct.
auto network = file.member(&app_config::network); // Hand a subsystem one member.
auto value = network.get();
value.port = 8443;
network.set(value);
file.store();                                     // Replaces the file in one step.
```

```toml
name = "demo"
started = 2026-01-02T03:04:05Z
version = 1

[network]
host = "example.org"
port = 8443
version = 1
```

- **The version key.** The `version` key in each table is libarude's, written
  from `config_version` and taken out of the table again before the rest is
  read, so the struct has no member for it. A struct that declares a data
  member called `version` does not satisfy `arude::config::configuration_c`
  and fails to compile, as the member would collide with the key.
- **Versions.** When a type changes, add a new type for the new version that
  names the old one as `previous_t`, and an `upgrade()` from the old one; see
  `arude/config/migration.hpp`. `load()` migrates an older file, and refuses
  one written by a newer build.
- **Missing parts.** Every field is required, unless it is a `std::optional`,
  which reads as `std::nullopt` when it is missing — even where the member has
  an initialiser. A missing file is an error too, unless `load_policy::create`
  is given, in which case the root is the struct's default. `create` does
  nothing for a file that is there.
- **What a store keeps.** The file is written from the struct, so keys and
  tables the struct does not declare, and comments, are not kept. `store()`
  refuses to write over data a newer build wrote, root or member, and replaces
  anything else this build cannot read, a broken hand-edit included;
  `overwrite()` writes over newer data on purpose.
- **Dates and times.** TOML's four date and time types read and write as
  `std::chrono::sys_time`, `local_time`, `year_month_day` and `hh_mm_ss`.
- **Transports.** `transport_file`, and `transport_https` with
  `-DARUDE_HTTPS=ON`. `to_toml()` and `from_toml()` work on text directly.

### reflect-cpp

The struct conversion is reflect-cpp's, pinned at 0.23.0 with toml++ 3.4.0 in
`CMakeLists.txt`, with one patch in `cmake/patches/` that lets MSVC read a
struct at all. libarude builds on more than its public API: it specialises
`rfl::parsing::Parser` for `versioned<>`, `rfl::TaggedUnion`, enumerations,
durations, and dates and times; replaces the internal `rfl::parsing::MapReader`;
derives its TOML reader and writer from reflect-cpp's, hiding the reader's
`read_array()` over the internal `VectorReader`, `ArrayReader` and
`TupleReader`; and names `rfl::internal`, and the enchantum copy reflect-cpp
bundles, in a few places. Those are reflect-cpp's implementation, so treat a
reflect-cpp upgrade as a change of its own: bump the version and run the whole
suite, the `test/configuration/test_toml_*` files above all.

One of its limits shows through: a configuration that contains a
`versioned<>` member or an `rfl::TaggedUnion` anywhere cannot also contain a
`std::variant`, an `rfl::Variant` or an `rfl::Result` anywhere, at any depth,
because reflect-cpp takes the first alternative that parses; that is a
compile error that says so, and an `rfl::TaggedUnion` is the way to have a
choice in a versioned configuration. Give each alternative an explicit
`rfl::Literal` tag field; one tagged by its type name has no field for the
tag, so `reject_unknown_fields` refuses it. A tag that names no alternative is
taken for one a newer build added: the load is refused, and `store()` does
not write over it.
The check cannot see into a class read through a custom
`rfl::parsing::Parser` specialisation, so a variant hidden in one is not
refused.

```cpp
struct circle { rfl::Literal<"circle"> kind; arude::config::versioned<shape_v2> shape; };
struct square { rfl::Literal<"square"> kind; std::int32_t side = 0; };

rfl::TaggedUnion<"kind", circle, square> outline = square{};
```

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

## Building

Requires CMake 4.2 or newer, Ninja, and a C++23-capable compiler — Clang 21 is
what the project is developed against. The first configure downloads
[magic_enum](https://github.com/Neargye/magic_enum),
[spdlog](https://github.com/gabime/spdlog),
[reflect-cpp](https://github.com/getml/reflect-cpp),
[standalone Asio](https://github.com/chriskohlhoff/asio) and Catch2 through
[CPM](https://github.com/cpm-cmake/CPM.cmake), so it needs network access; later
ones do not. `-DARUDE_NO_CONFIG=ON` skips reflect-cpp, and `-DARUDE_NO_NET=ON`
skips Asio.

Of those, only Catch2 is test-only. magic_enum and spdlog are MIT licensed, and
reflect-cpp comes with the configuration support. magic_enum and reflect-cpp
are part of the library's interface, so a consumer of the enum helpers or of
`arude/config.hpp` gets their headers on its include path. spdlog is not: it
is the back end behind the logging, compiled into libarude and linked into a
consumer, but no header of libarude includes it, so a consumer never sees its
headers or its compile definitions. Its symbols are still in the link, so a
consumer cannot link a second spdlog library beside it.

Asio is the standalone release, not Boost's, and nothing of Boost is fetched.
It is under the Boost Software License. Nothing in libarude uses it yet, so it
is not linked into the library: it is the `libarude_net_asio` target, which
carries its headers, `ASIO_STANDALONE`, `ASIO_NO_DEPRECATED` and the threading
library.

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
| `ARUDE_NO_CONFIG` | `OFF` | `ON` skips the reflect-cpp download, and with it `arude/config.hpp` |
| `ARUDE_NO_NET` | `OFF` | `ON` skips the standalone Asio download, its `libarude_net_asio` target and its test |
| `ARUDE_HTTPS` | `OFF` | `ON` adds the HTTPS configuration transport: downloads cpp-httplib and needs a TLS backend on the machine |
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
including when that check fails.

### Static analysis

`.clang-tidy` requires clang-tidy 21 and a compilation database, which the
build always generates:

```sh
clang-tidy -p build $(git ls-files 'src/*.cpp' 'test/*.cpp' 'benchmark/*.cpp')
```

Warnings are advisory locally; CI adds `--warnings-as-errors='*'`. Mechanical
findings can be applied with `--fix`, though the result is worth reading before
committing. Suppress a justified exception in place with `// NOLINT(check-name)`
rather than loosening the config.

### Formatting

`.clang-format` is authoritative and requires clang-format 21 or newer:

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
