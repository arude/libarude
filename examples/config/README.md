# Configuration example: a section from an https:// address

`https_config_example.cpp` fetches a configuration over HTTPS and reads its
`example` section into a struct. `fetch()` in it does the network part with
standalone Asio and OpenSSL; everything after that is `arude::config`, exactly
as for a file on disk:

```cpp
const auto fetched = fetch(where, ca_file);
const auto file = arude::config::document::parse(fetched.body, format_of(where, fetched.content_type));
const auto example = file.get<example_struct>("example");
```

The format comes from the address's extension (`.toml`, `.json`, `.xml`), or
else from the response's `Content-Type`. The server's certificate is checked
against the system's store and against the host name; Asio checks neither
unless told to.

## Building

Off by default, as it fetches Asio and needs OpenSSL 3, which the library
itself does not use:

```sh
cmake -S . -B build -G Ninja -DARUDE_BUILD_CONFIG_EXAMPLES=ON
ninja -C build arude_https_config_example
```

OpenSSL comes from the system: `libssl-dev` on Debian and Ubuntu, `openssl@3`
from Homebrew on macOS (pass `-DOPENSSL_ROOT_DIR=$(brew --prefix openssl@3)`),
and `vcpkg install openssl` on Windows.

## Trying it

Against a local server with a certificate of its own, passed as the second
argument in place of the system's store:

```sh
cd examples/config
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 1 \
  -subj /CN=localhost -addext subjectAltName=DNS:localhost \
  -keyout key.pem -out cert.pem
openssl s_server -accept 8443 -cert cert.pem -key key.pem -WWW &
../../build/examples/config/arude_https_config_example https://localhost:8443/example.toml cert.pem
```

```text
name:  edge
port:  8443
peers: ["a.example.com", "b.example.com"]
```

## Why OpenSSL is not fetched by CPM

CPM adds a dependency by running its CMake build inside ours. OpenSSL has no
CMake build: it is configured by a Perl script, `Configure`, and then built
with `make`, or `nmake` on Windows. So CPM could only download it, and an
`ExternalProject` would have to drive that build. That does not save a
contributor any setup:

- **Every machine needs the build tools.** Perl with its core modules, and on
  Windows NASM for the assembly too, unless it is built without it and runs
  slower. A Windows contributor would install Strawberry Perl and NASM just to
  configure libarude.
- **It is a long build, per build tree.** About 6,000 files of C, several
  minutes on every fresh build directory and in every CI job. CPM's source
  cache keeps the download, not the build.
- **A pinned copy misses security fixes.** System OpenSSL is patched by the
  distribution or the package manager as advisories come out. A copy pinned in
  `CMakeLists.txt` stays vulnerable until someone bumps it, in every program
  built from that commit.
- **Two OpenSSLs in one process clash.** A program that also links the
  system's (through libcurl, Qt Network, a database driver) would carry two
  copies with the same symbols.

Community CMake wrappers exist that do the `ExternalProject` part for you, but
they still need Perl and still compile all of OpenSSL. Taking it from the
system with `find_package(OpenSSL)` is what CMake and most projects do.
