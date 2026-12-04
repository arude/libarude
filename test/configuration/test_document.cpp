///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "arude/config/config_error.hpp"
#include "arude/config/document.hpp"
#include "test/helpers/temp_directory.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <rfl/Rename.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace
{

///
/// An enum, which is written by name.
///
enum class transfer_mode : std::uint8_t
{
  fast,
  safe
};

///
/// A nested struct, held in an array.
///
struct peer
{
  auto operator==(const peer&) const -> bool = default;

  std::string host;
  std::uint16_t port = 0;
};

///
/// Version 1 of a section.
///
struct network_v1
{
  static constexpr auto version = std::uint32_t{1};
  auto operator==(const network_v1&) const -> bool = default;

  std::uint16_t port = 0;
  std::string host;
};

///
/// Version 2 of the same section, with a field of every kind.
///
struct network_v2
{
  using previous_t = network_v1;
  static constexpr auto version = std::uint32_t{2};
  static auto upgrade(const network_v1& old) -> network_v2;
  auto operator==(const network_v2&) const -> bool = default;

  std::uint16_t port = 0;
  std::string host;
  transfer_mode mode = transfer_mode::safe;
  std::optional<std::string> name;
  std::vector<peer> peers;
  double ratio = 0.0;
  bool enabled = false;
};

///
///
auto network_v2::upgrade(const network_v1& old) -> network_v2
{
  return {.port = old.port, .host = old.host};
}

///
/// A section older than the one in the samples.
///
struct camera_v4
{
  static constexpr auto version = std::uint32_t{4};

  std::int64_t mask = 0;
};

///
/// The section the samples hold, written by another program.
///
struct camera_v5
{
  static constexpr auto version = std::uint32_t{5};

  std::string started;
  std::int64_t mask = 0;
};

// The data member cannot be called version, which the static member is, but
// reflect-cpp can still be asked to write it under that name.
struct has_version_field
{
  static constexpr auto version = std::uint32_t{1};

  rfl::Rename<"version", int> clash;
};

///
/// A text in one format.
///
struct sample
{
  arude::config::file_format format;
  std::string_view text;
};

inline constexpr auto toml_sample = std::string_view{R"(# Shared by several programs.

# Network settings.
[network]
version = 1
# Port to listen on.
port = 1000
host = "example.org" # Trailing.

# Owned by the camera program.
[camera]
version = 5
started = 2026-01-02T03:04:05Z
mask = 0xff # Bit mask.
)"};

inline constexpr auto json_sample = std::string_view{R"(// Shared by several programs.
{
  // Network settings.
  "network": {
    "version": 1,
    // Port to listen on.
    "port": 1000,
    "host": "example.org" // Trailing.
  },
  // Owned by the camera program.
  "camera": {
    "version": 5,
    // Bit mask.
    "mask": 255
  }
}
)"};

inline constexpr auto xml_sample = std::string_view{R"(<?xml version="1.0" encoding="UTF-8"?>
<!-- Shared by several programs. -->
<config>
  <!-- Network settings. -->
  <network>
    <version>1</version>
    <!-- Port to listen on. -->
    <port>1000</port>
    <host>example.org</host>
  </network>
  <!-- Owned by the camera program. -->
  <camera>
    <version>5</version>
    <!-- Bit mask. -->
    <mask>255</mask>
  </camera>
</config>
)"};

///
/// \return The same content in each format.
///
auto samples() -> std::vector<sample>
{
  return {
    {.format = arude::config::file_format::toml, .text = toml_sample},
    {.format = arude::config::file_format::json, .text = json_sample},
    { .format = arude::config::file_format::xml,  .text = xml_sample}
  };
}

///
/// \return A section with no field left at its default.
///
auto full_network() -> network_v2
{
  return {
    .port = 8080,
    .host = "localhost",
    .mode = transfer_mode::fast,
    .name = "main",
    .peers = {{.host = "a", .port = 1}, {.host = "b", .port = 2}},
    .ratio = 0.1,
    .enabled = true
  };
}

///
/// \return The error call throws, or nothing if it does not throw.
///
auto error_of(const auto& call) -> std::optional<arude::config::config_error>
{
  try
  {
    call();
  }
  catch(const arude::config::exception_t& error)
  {
    return error.data();
  }
  return std::nullopt;
}

} // namespace

TEST_CASE("an old section is read through the upgrade chain", "[config]")
{
  const auto [format, text] = GENERATE(from_range(samples()));
  const auto file = arude::config::document::parse(text, format);

  const auto network = file.get<network_v2>("network");

  CHECK(network == network_v2{.port = 1000, .host = "example.org"});
  CHECK(file.version("network") == 1);
  CHECK(file.version("camera") == 5);
}

TEST_CASE("writing one section keeps the others and the comments", "[config]")
{
  const auto [format, text] = GENERATE(from_range(samples()));
  auto file = arude::config::document::parse(text, format);

  file.set("network", full_network());
  const auto written = file.to_string();
  INFO(written);

  CHECK(written.contains("Shared by several programs."));
  CHECK(written.contains("Network settings."));
  CHECK(written.contains("Port to listen on."));
  CHECK(written.contains("Owned by the camera program."));
  CHECK(written.contains("Bit mask."));

  const auto reread = arude::config::document::parse(written, format);
  CHECK(reread.get<network_v2>("network") == full_network());
  CHECK(reread.version("network") == 2);
  CHECK(reread.version("camera") == 5);
}

TEST_CASE("a section written by a newer program is never touched", "[config]")
{
  const auto [format, text] = GENERATE(from_range(samples()));
  auto file = arude::config::document::parse(text, format);
  const auto before = file.to_string();

  CHECK(
    error_of([&] -> void { std::ignore = file.get<camera_v4>("camera"); }) ==
    arude::config::config_error::invalid_version);
  CHECK(
    error_of([&] -> void { file.set("camera", camera_v4{.mask = 1}); }) ==
    arude::config::config_error::invalid_version);
  CHECK(file.to_string() == before);
}

TEST_CASE("values that do not fit their field are rejected", "[config]")
{
  const auto [format, text] = GENERATE(
    sample{.format = arude::config::file_format::toml, .text = "[network]\nversion = 1\nport = 70000\nhost = \"x\"\n"},
    sample{
      .format = arude::config::file_format::json, .text = R"({"network": {"version": 1, "port": 70000, "host": "x"}})"},
    sample{
      .format = arude::config::file_format::xml,
      .text = "<config><network><version>1</version><port>70000</port><host>x</host></network></config>"});
  const auto file = arude::config::document::parse(text, format);

  CHECK(
    error_of([&] -> void { std::ignore = file.get<network_v1>("network"); }) ==
    arude::config::config_error::invalid_payload);
}

TEST_CASE("required fields, versions and sections must be there", "[config]")
{
  const auto [format, text] = GENERATE(
    sample{.format = arude::config::file_format::toml, .text = "[network]\nversion = 1\nport = 1\n[bare]\nport = 1\n"},
    sample{
      .format = arude::config::file_format::json,
      .text = R"({"network": {"version": 1, "port": 1}, "bare": {"port": 1}})"},
    sample{
      .format = arude::config::file_format::xml,
      .text = "<config><network><version>1</version><port>1</port></network><bare><port>1</port></bare></config>"});
  const auto file = arude::config::document::parse(text, format);

  CHECK(
    error_of([&] -> void { std::ignore = file.get<network_v1>("network"); }) ==
    arude::config::config_error::invalid_payload);
  CHECK(
    error_of([&] -> void { std::ignore = file.get<network_v1>("bare"); }) ==
    arude::config::config_error::invalid_version);
  CHECK(
    error_of([&] -> void { std::ignore = file.get<network_v1>("missing"); }) == arude::config::config_error::not_found);
  CHECK(file.get_or_default<network_v1>("missing") == network_v1{});
}

TEST_CASE("empty strings, containers and optionals round-trip", "[config]")
{
  const auto format =
    GENERATE(arude::config::file_format::toml, arude::config::file_format::json, arude::config::file_format::xml);
  const auto value = GENERATE(network_v2{}, network_v2{.name = ""}, network_v2{.peers = {{}}}, full_network());
  auto file = arude::config::document{format};

  file.set("network", value);
  INFO(file.to_string());

  CHECK(arude::config::document::parse(file.to_string(), format).get<network_v2>("network") == value);
}

TEST_CASE("a field named version is refused", "[config]")
{
  auto file = arude::config::document{arude::config::file_format::toml};

  CHECK(
    error_of([&] -> void { file.set("clash", has_version_field{}); }) == arude::config::config_error::invalid_payload);
}

TEST_CASE("TOML keeps dates and number spellings of a rewritten section", "[config]")
{
  auto file = arude::config::document::parse(toml_sample, arude::config::file_format::toml);

  auto camera = file.get<camera_v5>("camera");
  CHECK(camera.started == "2026-01-02T03:04:05Z");
  camera.mask = 0x0f;
  file.set("camera", camera);
  const auto written = file.to_string();
  INFO(written);

  CHECK(written.contains("started = 2026-01-02T03:04:05Z"));
  CHECK(written.contains("mask = 0x"));
  CHECK(written.contains("# Trailing."));
}

TEST_CASE("documents are saved and loaded by extension", "[config]")
{
  const auto extension = GENERATE(std::string_view{".toml"}, std::string_view{".json"}, std::string_view{".xml"});
  const auto directory = test_helpers::temp_directory{"arude_config_test_document"};
  const auto path = directory.file(std::string{"settings"} + std::string{extension});

  CHECK(
    error_of([&] -> void { std::ignore = arude::config::document::load(path); }) ==
    arude::config::config_error::not_found);
  auto file = arude::config::document::load(path, arude::config::if_missing::create);
  file.set("network", full_network());
  file.save(path);

  CHECK(arude::config::document::load(path).get<network_v2>("network") == full_network());
  CHECK(
    error_of([&] -> void { std::ignore = arude::config::document::format_of("settings.ini"); }) ==
    arude::config::config_error::unsupported_format);
}
