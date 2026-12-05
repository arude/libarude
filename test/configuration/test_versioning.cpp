///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Reading a section through its upgrade chain: every stored version the
/// chain reaches is upgraded step by step, and every other version is refused.
///

#include "arude/config/config_error.hpp"
#include "arude/config/document.hpp"
#include "test/configuration/helpers/config_test.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <cstdint>
#include <format>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

namespace versioning_test
{
namespace
{

///
/// Version 2, the oldest the chain reaches.
///
struct server_v2
{
  static constexpr auto version = std::uint32_t{2};

  std::string address;
};

///
/// Version 3: the address is split into host and port.
///
struct server_v3
{
  using previous_t = server_v2;

  static constexpr auto version = std::uint32_t{3};

  static auto upgrade(const server_v2& old) -> server_v3;

  std::string host;
  std::uint16_t port = 0;
  std::vector<std::string> steps;
};

///
/// Version 5, skipping a version number: a timeout is added.
///
struct server_v5
{
  using previous_t = server_v3;

  static constexpr auto version = std::uint32_t{5};

  static auto upgrade(const server_v3& old) -> server_v5;

  std::string host;
  std::uint16_t port = 0;
  std::int32_t timeout = 0;
  std::vector<std::string> steps;
};

///
/// A section whose upgrade refuses what it is given.
///
struct strict_v1
{
  static constexpr auto version = std::uint32_t{1};

  std::int32_t value = 0;
};

///
/// The version after strict_v1, whose upgrade throws for a negative value.
///
struct strict_v2
{
  using previous_t = strict_v1;

  static constexpr auto version = std::uint32_t{2};

  static auto upgrade(const strict_v1& old) -> strict_v2;

  std::int32_t value = 0;
};

///
///
auto server_v3::upgrade(const server_v2& old) -> server_v3
{
  const auto colon = old.address.find(':');
  return {
    .host = old.address.substr(0, colon),
    .port = static_cast<std::uint16_t>(std::stoi(old.address.substr(colon + 1))),
    .steps = {"2 to 3"}};
}

///
///
auto server_v5::upgrade(const server_v3& old) -> server_v5
{
  auto steps = old.steps;
  steps.emplace_back("3 to 5");
  return {.host = old.host, .port = old.port, .timeout = 30, .steps = steps};
}

///
///
auto strict_v2::upgrade(const strict_v1& old) -> strict_v2
{
  if(old.value < 0)
  {
    throw std::invalid_argument{"negative"};
  }
  return {.value = old.value};
}

///
/// \param version The version to store.
/// \param fields The section's fields, as TOML.
/// \return A TOML document holding a section named server.
///
auto stored(const std::uint32_t version, const std::string& fields) -> arude::config::document
{
  return arude::config::document::parse(
    std::format("[server]\nversion = {}\n{}", version, fields), arude::config::file_format::toml);
}

} // namespace
} // namespace versioning_test

TEST_CASE("the current version is read as it is", "[config][versioning]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = arude::config::document{format};
  file.set("server", versioning_test::server_v5{.host = "h", .port = 1, .timeout = 2, .steps = {}});

  const auto server = file.get<versioning_test::server_v5>("server");

  CHECK(server.host == "h");
  CHECK(server.timeout == 2);
  CHECK(server.steps.empty());
}

TEST_CASE("an older version is upgraded through every step in order", "[config][versioning]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = arude::config::document{format};
  file.set("server", versioning_test::server_v2{.address = "example.org:8080"});

  const auto server = file.get<versioning_test::server_v5>("server");

  CHECK(server.host == "example.org");
  CHECK(server.port == 8080);
  CHECK(server.timeout == 30);
  CHECK(server.steps == std::vector<std::string>{"2 to 3", "3 to 5"});
  CHECK(file.version("server") == 2);
}

TEST_CASE("an upgrade starts at the version stored, not at the oldest", "[config][versioning]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = arude::config::document{format};
  file.set("server", versioning_test::server_v3{.host = "h", .port = 9, .steps = {"written as 3"}});

  const auto server = file.get<versioning_test::server_v5>("server");

  CHECK(server.steps == std::vector<std::string>{"written as 3", "3 to 5"});
}

TEST_CASE("an intermediate type reads the versions below it", "[config][versioning]")
{
  auto file = arude::config::document{arude::config::file_format::toml};
  file.set("server", versioning_test::server_v2{.address = "a:1"});

  CHECK(file.get<versioning_test::server_v3>("server").port == 1);
}

TEST_CASE("a version the chain does not reach is refused", "[config][versioning]")
{
  const auto version = GENERATE(std::uint32_t{0}, std::uint32_t{1}, std::uint32_t{4}, std::uint32_t{6});
  INFO(version);
  const auto file = versioning_test::stored(version, "host = \"h\"\n");

  CHECK(
    config_test::error_of([&] -> void { std::ignore = file.get<versioning_test::server_v5>("server"); }) ==
    arude::config::config_error::invalid_version);
}

TEST_CASE("a version between two steps is refused, not read as the next one", "[config][versioning]")
{
  // Version 4 lies between 3 and 5; no type in the chain is version 4.
  const auto file = versioning_test::stored(4, "host = \"h\"\nport = 1\ntimeout = 1\nsteps = []\n");

  CHECK(
    config_test::error_of([&] -> void { std::ignore = file.get<versioning_test::server_v5>("server"); }) ==
    arude::config::config_error::invalid_version);
}

TEST_CASE("an older section is read with the older type's fields", "[config][versioning]")
{
  // Valid as version 5, but stored as version 2, which requires address.
  const auto file = versioning_test::stored(2, "host = \"h\"\nport = 1\ntimeout = 1\nsteps = []\n");

  CHECK(
    config_test::error_of([&] -> void { std::ignore = file.get<versioning_test::server_v5>("server"); }) ==
    arude::config::config_error::invalid_payload);
}

TEST_CASE("get_or_default() upgrades as get() does", "[config][versioning]")
{
  auto file = arude::config::document{arude::config::file_format::json};
  file.set("server", versioning_test::server_v2{.address = "b:2"});

  CHECK(file.get_or_default<versioning_test::server_v5>("server").port == 2);
}

TEST_CASE("writing the upgraded section stores the new version", "[config][versioning]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = arude::config::document{format};
  file.set("server", versioning_test::server_v2{.address = "c:3"});

  file.set("server", file.get<versioning_test::server_v5>("server"));

  CHECK(file.version("server") == 5);
  CHECK(
    config_test::error_of([&] -> void { file.set("server", versioning_test::server_v2{}); }) ==
    arude::config::config_error::invalid_version);
}

TEST_CASE("an exception from upgrade() reaches the caller as it was thrown", "[config][versioning]")
{
  auto file = arude::config::document{arude::config::file_format::toml};
  file.set("strict", versioning_test::strict_v1{.value = -1});

  CHECK_THROWS_AS(file.get<versioning_test::strict_v2>("strict"), std::invalid_argument);

  file.set("strict", versioning_test::strict_v1{.value = 1});
  CHECK(file.get<versioning_test::strict_v2>("strict").value == 1);
}

TEST_CASE("fields the type does not know are ignored on read", "[config][versioning]")
{
  const auto file = arude::config::document::parse(
    "[strict]\nversion = 1\nvalue = 3\nadded_later = true\n", arude::config::file_format::toml);

  CHECK(file.get<versioning_test::strict_v1>("strict").value == 3);
}
