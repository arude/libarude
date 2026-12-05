///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// A multi-part TOML file on disk, as a program keeps its settings:
///
///     arude_toml_file_example [file.toml]
///
/// The file starts as an older version of the program left it: a version 1
/// [network] section, a [camera] section another program owns, and comments.
/// The program then
///  1. loads it,
///  2. reads [network], upgraded from version 1 on the way,
///  3. reads [display], which is not there yet, as its defaults,
///  4. changes both and saves, back to the file it loaded.
/// [camera] and the comments come through, but for one thing toml11 does
/// to the whole file: a comment at the end of a line is written above it.
///
#include "arude/config.hpp"
#include "arude/exception_report.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{

///
/// The [network] section as the program's first release wrote it.
///
struct network_v1
{
  static constexpr auto version = std::uint32_t{1};

  std::string host;
  std::uint16_t port = 0;
};

///
/// The [network] section now: one address, and a list of peers.
///
struct network_v2
{
  using previous_t = network_v1;

  static constexpr auto version = std::uint32_t{2};

  ///
  /// Converts a section a version 1 program wrote.
  ///
  static auto upgrade(const network_v1& old) -> network_v2;

  std::string address;
  std::vector<std::string> peers;
};

///
///
auto network_v2::upgrade(const network_v1& old) -> network_v2
{
  return {.address = std::format("{}:{}", old.host, old.port), .peers = {}};
}

///
/// How the light is set, as the display picks it.
///
enum class brightness : std::uint8_t
{
  low,
  normal,
  high
};

///
/// The [display] section, new in this release.
///
struct display_v1
{
  static constexpr auto version = std::uint32_t{1};

  brightness level = brightness::normal;
  bool dark_mode = false;
};

///
/// What the file holds before this program first runs.
///
inline constexpr auto first_release_file = std::string_view{
  R"(# Settings of the example program.

# Owned by the camera driver; this program never names it.
[camera]
version = 5
mask = 0xff # Every channel.

# Where to reach the server.
[network]
version = 1
host = "example.com"
port = 8443
)"};

} // namespace

///
///
auto main(const int argc, char* argv[]) -> int
{
  try
  {
    const auto args = std::span{argv, static_cast<std::size_t>(argc)};
    const auto path = args.size() > 1 ? std::filesystem::path{args[1]}
                                      : std::filesystem::temp_directory_path() / "arude_toml_file_example.toml";

    // Set the scene: the file as the first release left it.
    arude::config::document::parse(first_release_file, arude::config::file_format::toml).save(path);
    std::println("{} before:\n{}", path.string(), first_release_file);

    // 1. Load. The format comes from the extension.
    auto file = arude::config::document::load(path);

    // 2. Version 1 on disk, read as version 2 through network_v2::upgrade().
    auto network = file.get<network_v2>("network");
    network.peers = {"a.example.com", "b.example.com"};

    // 3. Not in the file yet, so the defaults.
    auto display = file.get_or_default<display_v1>("display");
    display.level = brightness::high;

    // 4. Write both sections, then the file, back where it was loaded from.
    file.set("network", network);
    file.set("display", display);
    file.save();

    std::println("{} after:\n{}", path.string(), arude::config::document::load(path).to_string());
    return 0;
  }
  catch(...)
  {
    // The report can itself throw, out of memory or writing to stderr, and
    // nothing may leave main().
    try
    {
      std::println(stderr, "{}", arude::exception_report());
    }
    catch(...) // NOLINT(bugprone-empty-catch): There is nowhere left to report to.
    {
    }
    return 1;
  }
}
