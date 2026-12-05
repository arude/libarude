///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// A single-part document: one struct, its version and fields at the top level
/// of the file, read and written by the members without a section name.
///

#include "arude/config/config_error.hpp"
#include "arude/config/document.hpp"
#include "test/configuration/helpers/config_test.hpp"
#include "test/helpers/temp_directory.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstdint>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace single_part_test
{
namespace
{

using arude::config::config_error;
using arude::config::document;
using arude::config::file_format;
using arude::config::part_mode;

///
/// The first version of the struct a file holds.
///
struct network_v1
{
  static constexpr auto version = std::uint32_t{1};

  std::string host;
  std::int32_t port = 0;
};

///
/// The second, upgradable from the first.
///
struct network_v2
{
  using previous_t = network_v1;

  static constexpr auto version = std::uint32_t{2};

  static auto upgrade(const network_v1& old) -> network_v2
  {
    return {.address = old.host + ":" + std::to_string(old.port), .peers = {}};
  }

  auto operator==(const network_v2&) const -> bool = default;

  std::string address;
  std::vector<std::string> peers;
};

///
/// \return A value with every field set.
///
auto sample() -> network_v2
{
  return {
    .address = "example.com:8443", .peers = {"a.example.com", "b.example.com"}
  };
}

///
/// A file written by hand in one format.
///
struct written
{
  file_format format = file_format::toml;
  std::string text;
};

///
/// \return The same single-part file at version 1, in each format.
///
auto version_1_files() -> std::vector<written>
{
  return {
    {.format = file_format::toml,.text = "version = 1\nhost = \"example.com\"\nport = 8443\n"                                 },
    {.format = file_format::json, .text = R"({"version": 1, "host": "example.com", "port": 8443})"},
    { .format = file_format::xml,
     .text = "<config><version>1</version><host>example.com</host><port>8443</port></config>"     },
  };
}

///
/// \return The same single-part file at version 2, with a comment heading the
///         file and one on the address, in each format.
///
auto commented_files() -> std::vector<written>
{
  return {
    {.format = file_format::toml,
     .text = "# Heading.\n\n# On the address.\naddress = \"old\"\npeers = []\nversion = 2\n"                         },
    {.format = file_format::json,
     .text = "// Heading.\n{\n  // On the address.\n  \"address\": \"old\",\n  \"peers\": [],\n  \"version\": 2\n}\n"},
    { .format = file_format::xml,
     .text = "<!-- Heading. -->\n<config>\n  <!-- On the address. -->\n  <address>old</address>\n  "
     "<version>2</version>\n</config>\n"                                                                             },
  };
}

} // namespace
} // namespace single_part_test

TEST_CASE("a single-part document writes its struct at the top level and reads it back", "[config][single]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = single_part_test::document{format, single_part_test::part_mode::single};
  CHECK(file.parts() == single_part_test::part_mode::single);
  file.set(single_part_test::sample());

  const auto read = single_part_test::document::parse(file.to_string(), format, single_part_test::part_mode::single);
  CHECK(read.contains());
  CHECK(read.version() == 2U);
  CHECK(read.get<single_part_test::network_v2>() == single_part_test::sample());
}

TEST_CASE("a single-part file holds its version and fields at the top level", "[config][single]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = single_part_test::document{format, single_part_test::part_mode::single};
  file.set(single_part_test::sample());

  // Read as sections, the top-level entries are fields, not sections.
  const auto as_sections = single_part_test::document::parse(file.to_string(), format);
  CHECK(
    config_test::error_of([&as_sections] -> void { std::ignore = as_sections.contains("address"); }) ==
    single_part_test::config_error::invalid_payload);
}

TEST_CASE("a single-part document upgrades an older struct", "[config][single]")
{
  for(const auto& [format, text] : single_part_test::version_1_files())
  {
    INFO(config_test::name_of(format));
    const auto file = single_part_test::document::parse(text, format, single_part_test::part_mode::single);
    CHECK(file.version() == 1U);
    CHECK(file.get<single_part_test::network_v2>() == single_part_test::network_v2{.address = "example.com:8443"});
  }
}

TEST_CASE("an empty single-part document holds nothing", "[config][single]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = single_part_test::document::parse("", format, single_part_test::part_mode::single);
  CHECK_FALSE(file.contains());
  CHECK_FALSE(file.version().has_value());
  CHECK(
    config_test::error_of([&file] -> void { std::ignore = file.get<single_part_test::network_v2>(); }) ==
    single_part_test::config_error::not_found);
  CHECK(file.get_or_default<single_part_test::network_v2>() == single_part_test::network_v2{});
  CHECK_FALSE(file.erase());
}

TEST_CASE("set() keeps the comments of a single-part file", "[config][single]")
{
  for(const auto& [format, text] : single_part_test::commented_files())
  {
    INFO(config_test::name_of(format));
    auto file = single_part_test::document::parse(text, format, single_part_test::part_mode::single);
    file.set(single_part_test::sample());
    const auto rewritten = file.to_string();
    CHECK_THAT(rewritten, Catch::Matchers::ContainsSubstring("Heading."));
    CHECK_THAT(rewritten, Catch::Matchers::ContainsSubstring("On the address."));
    CHECK_THAT(rewritten, Catch::Matchers::ContainsSubstring("example.com:8443"));
  }
}

TEST_CASE("erase() empties a single-part file but for the comment heading it", "[config][single]")
{
  for(const auto& [format, text] : single_part_test::commented_files())
  {
    INFO(config_test::name_of(format));
    auto file = single_part_test::document::parse(text, format, single_part_test::part_mode::single);
    CHECK(file.erase());
    CHECK_FALSE(file.contains());
    const auto emptied = file.to_string();
    CHECK_THAT(emptied, Catch::Matchers::ContainsSubstring("Heading."));
    CHECK_THAT(emptied, !Catch::Matchers::ContainsSubstring("old"));
  }
}

TEST_CASE("set() leaves a newer single part alone", "[config][single]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = single_part_test::document{format, single_part_test::part_mode::single};
  file.set(single_part_test::sample());
  const auto newer = single_part_test::document::parse(file.to_string(), format, single_part_test::part_mode::single);
  auto older = newer;
  const auto before = older.to_string();
  CHECK(
    config_test::error_of([&older] -> void { older.set(single_part_test::network_v1{.host = "h", .port = 1}); }) ==
    single_part_test::config_error::invalid_version);
  CHECK(older.to_string() == before);
}

TEST_CASE("a member taking a section name refuses a single-part document", "[config][single]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = single_part_test::document{format, single_part_test::part_mode::single};
  const auto wrong = single_part_test::config_error::wrong_part_mode;
  CHECK(config_test::error_of([&file] -> void { std::ignore = file.contains("a"); }) == wrong);
  CHECK(config_test::error_of([&file] -> void { std::ignore = file.version("a"); }) == wrong);
  CHECK(config_test::error_of([&file] -> void { std::ignore = file.get<single_part_test::network_v2>("a"); }) == wrong);
  CHECK(
    config_test::error_of([&file] -> void { std::ignore = file.get_or_default<single_part_test::network_v2>("a"); }) ==
    wrong);
  CHECK(config_test::error_of([&file] -> void { file.set("a", single_part_test::sample()); }) == wrong);
  CHECK(config_test::error_of([&file] -> void { std::ignore = file.erase("a"); }) == wrong);
  CHECK_FALSE(file.contains());
}

TEST_CASE("a member taking no section name refuses a multi-part document", "[config][single]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = single_part_test::document{format};
  CHECK(file.parts() == single_part_test::part_mode::multiple);
  const auto wrong = single_part_test::config_error::wrong_part_mode;
  CHECK(config_test::error_of([&file] -> void { std::ignore = file.contains(); }) == wrong);
  CHECK(config_test::error_of([&file] -> void { std::ignore = file.version(); }) == wrong);
  CHECK(config_test::error_of([&file] -> void { std::ignore = file.get<single_part_test::network_v2>(); }) == wrong);
  CHECK(
    config_test::error_of([&file] -> void { std::ignore = file.get_or_default<single_part_test::network_v2>(); }) ==
    wrong);
  CHECK(config_test::error_of([&file] -> void { file.set(single_part_test::sample()); }) == wrong);
  CHECK(config_test::error_of([&file] -> void { std::ignore = file.erase(); }) == wrong);
}

TEST_CASE("a multi-part file read as a single part has no version at the top", "[config][single]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto sections = single_part_test::document{format};
  sections.set("network", single_part_test::sample());
  const auto file =
    single_part_test::document::parse(sections.to_string(), format, single_part_test::part_mode::single);
  CHECK(file.contains());
  CHECK_FALSE(file.version().has_value());
  CHECK(
    config_test::error_of([&file] -> void { std::ignore = file.get<single_part_test::network_v2>(); }) ==
    single_part_test::config_error::invalid_version);
}

TEST_CASE("a copied or moved-from single-part document stays single-part", "[config][single]")
{
  auto file = single_part_test::document{single_part_test::file_format::toml, single_part_test::part_mode::single};
  file.set(single_part_test::sample());
  const auto copy = file;
  CHECK(copy.parts() == single_part_test::part_mode::single);
  CHECK(copy.get<single_part_test::network_v2>() == single_part_test::sample());

  const auto moved = std::move(file);
  CHECK(moved.get<single_part_test::network_v2>() == single_part_test::sample());
  // A moved-from document is an empty one in the same format and mode.
  // NOLINTNEXTLINE(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
  CHECK(file.parts() == single_part_test::part_mode::single);
  CHECK_FALSE(file.contains());
  file.set(single_part_test::sample());
  CHECK(file.get<single_part_test::network_v2>() == single_part_test::sample());
}

TEST_CASE("a single-part document is saved and loaded as one", "[config][single]")
{
  const auto directory = test_helpers::temp_directory{"arude_config_single_part"};
  const auto path = directory.file("network.json");
  auto file =
    single_part_test::document::load(path, arude::config::if_missing::create, single_part_test::part_mode::single);
  CHECK(file.format() == single_part_test::file_format::json);
  file.set(single_part_test::sample());
  file.save(path);

  const auto loaded =
    single_part_test::document::load(path, arude::config::if_missing::fail, single_part_test::part_mode::single);
  CHECK(loaded.parts() == single_part_test::part_mode::single);
  CHECK(loaded.get<single_part_test::network_v2>() == single_part_test::sample());
}
