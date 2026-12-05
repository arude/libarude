///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::config::document's interface, in every format: making and parsing a
/// document, looking sections up, reading, writing and erasing them, and
/// copying and moving the document.
///

#include "arude/config/config_error.hpp"
#include "arude/config/document.hpp"
#include "test/configuration/helpers/config_test.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace document_api_test
{
namespace
{

///
/// A section with two fields.
///
struct point
{
  static constexpr auto version = std::uint32_t{1};

  auto operator==(const point&) const -> bool = default;

  std::int32_t x = 0;
  std::int32_t y = 0;
};

///
/// A newer version of point, which nothing upgrades to.
///
struct point_v2
{
  static constexpr auto version = std::uint32_t{2};

  std::int32_t x = 0;
};

///
/// A text in one format.
///
struct sample
{
  arude::config::file_format format = arude::config::file_format::toml;
  std::string_view text;
};

///
/// \return Two sections, point at version 1 and other at version 7, in each format.
///
auto two_sections() -> std::vector<sample>
{
  return {
    {.format = arude::config::file_format::toml,
     .text = "[point]\nversion = 1\nx = 1\ny = 2\n\n[other]\nversion = 7\nname = \"kept\"\n"        },
    {.format = arude::config::file_format::json,
     .text = R"({"point": {"version": 1, "x": 1, "y": 2}, "other": {"version": 7, "name": "kept"}})"},
    { .format = arude::config::file_format::xml,
     .text = "<config><point><version>1</version><x>1</x><y>2</y></point>"
     "<other><version>7</version><name>kept</name></other></config>"                                }
  };
}

///
/// \return A top-level entry named scalar that is not a section, in each format.
///
auto scalar_entry() -> std::vector<sample>
{
  return {
    {.format = arude::config::file_format::toml,                        .text = "scalar = 5\n"},
    {.format = arude::config::file_format::json,                    .text = R"({"scalar": 5})"},
    { .format = arude::config::file_format::xml, .text = "<config><scalar>5</scalar></config>"}
  };
}

} // namespace
} // namespace document_api_test

TEST_CASE("a new document is empty and in the format it was made in", "[config][document]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  const auto file = arude::config::document{format};

  CHECK(file.format() == format);
  CHECK_FALSE(file.contains("point"));
  CHECK_FALSE(file.version("point").has_value());
  CHECK(arude::config::document::parse(file.to_string(), format).to_string() == file.to_string());
}

TEST_CASE("empty or blank text parses as an empty document", "[config][document]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  const auto text = GENERATE(std::string_view{}, std::string_view{" \n\t\r\n"});
  INFO(config_test::name_of(format));

  const auto file = arude::config::document::parse(text, format);

  CHECK(file.format() == format);
  CHECK(file.to_string() == arude::config::document{format}.to_string());
}

TEST_CASE("text that does not parse is invalid_payload", "[config][document]")
{
  const auto [format, text] = GENERATE(
    document_api_test::sample{.format = arude::config::file_format::toml, .text = "[point"},
    document_api_test::sample{.format = arude::config::file_format::toml, .text = "x = 1\nx = 2\n"},
    document_api_test::sample{.format = arude::config::file_format::json, .text = "{"},
    document_api_test::sample{.format = arude::config::file_format::json, .text = "[1, 2]"},
    document_api_test::sample{.format = arude::config::file_format::json, .text = "5"},
    document_api_test::sample{.format = arude::config::file_format::json, .text = R"({"a": {}, "a": {}})"},
    document_api_test::sample{.format = arude::config::file_format::xml, .text = "<config><point></config>"},
    document_api_test::sample{.format = arude::config::file_format::xml, .text = "<!-- No element. -->"});
  INFO(text);

  CHECK(
    config_test::error_of([&] -> void { std::ignore = arude::config::document::parse(text, format); }) ==
    arude::config::config_error::invalid_payload);
}

TEST_CASE("contains() and version() report the sections there are", "[config][document]")
{
  const auto [format, text] = GENERATE(from_range(document_api_test::two_sections()));
  INFO(config_test::name_of(format));
  const auto file = arude::config::document::parse(text, format);

  CHECK(file.format() == format);
  CHECK(file.contains("point"));
  CHECK(file.contains("other"));
  CHECK_FALSE(file.contains("missing"));
  CHECK_FALSE(file.contains("Point"));
  CHECK(file.version("point") == 1);
  CHECK(file.version("other") == 7);
  CHECK_FALSE(file.version("missing").has_value());
}

TEST_CASE("version() is nothing for a section without a valid version", "[config][document]")
{
  const auto version = GENERATE(as<std::string>{}, "-1", "4294967296", "1.0", "true", "[1]");
  const auto file = arude::config::document::parse(
    std::format("[point]\nversion = {}\nx = 1\n", version), arude::config::file_format::toml);
  INFO(version);

  CHECK(file.contains("point"));
  CHECK_FALSE(file.version("point").has_value());
}

TEST_CASE("version() reads the whole std::uint32_t range", "[config][document]")
{
  const auto file = arude::config::document::parse(
    "[low]\nversion = 0\n[high]\nversion = 4294967295\n", arude::config::file_format::toml);

  CHECK(file.version("low") == 0);
  CHECK(file.version("high") == 4294967295U);
}

TEST_CASE("a section without a version field has no version", "[config][document]")
{
  const auto [format, text] = GENERATE(
    document_api_test::sample{.format = arude::config::file_format::toml, .text = "[point]\nx = 1\ny = 2\n"},
    document_api_test::sample{.format = arude::config::file_format::json, .text = R"({"point": {"x": 1, "y": 2}})"},
    document_api_test::sample{
      .format = arude::config::file_format::xml, .text = "<config><point><x>1</x><y>2</y></point></config>"});
  INFO(config_test::name_of(format));
  const auto file = arude::config::document::parse(text, format);

  CHECK(file.contains("point"));
  CHECK_FALSE(file.version("point").has_value());
  CHECK(
    config_test::error_of([&] -> void { std::ignore = file.get<document_api_test::point>("point"); }) ==
    arude::config::config_error::invalid_version);
  CHECK(
    config_test::error_of([&] -> void { std::ignore = file.get_or_default<document_api_test::point>("point"); }) ==
    arude::config::config_error::invalid_version);
}

TEST_CASE("get() reads a section and get_or_default() stands in for a missing one", "[config][document]")
{
  const auto [format, text] = GENERATE(from_range(document_api_test::two_sections()));
  INFO(config_test::name_of(format));
  const auto file = arude::config::document::parse(text, format);

  CHECK(file.get<document_api_test::point>("point") == document_api_test::point{.x = 1, .y = 2});
  CHECK(file.get_or_default<document_api_test::point>("point") == document_api_test::point{.x = 1, .y = 2});
  CHECK(file.get_or_default<document_api_test::point>("missing") == document_api_test::point{});
  CHECK(
    config_test::error_of([&] -> void { std::ignore = file.get<document_api_test::point>("missing"); }) ==
    arude::config::config_error::not_found);
}

TEST_CASE("get() refuses a section at another version, get_or_default() as well", "[config][document]")
{
  const auto [format, text] = GENERATE(from_range(document_api_test::two_sections()));
  INFO(config_test::name_of(format));
  const auto file = arude::config::document::parse(text, format);

  CHECK(
    config_test::error_of([&] -> void { std::ignore = file.get<document_api_test::point_v2>("point"); }) ==
    arude::config::config_error::invalid_version);
  CHECK(
    config_test::error_of([&] -> void { std::ignore = file.get<document_api_test::point>("other"); }) ==
    arude::config::config_error::invalid_version);
  CHECK(
    config_test::error_of([&] -> void { std::ignore = file.get_or_default<document_api_test::point>("other"); }) ==
    arude::config::config_error::invalid_version);
}

TEST_CASE("an error names the section it is about", "[config][document]")
{
  const auto file = arude::config::document::parse("[other]\nversion = 7\n", arude::config::file_format::toml);

  try
  {
    std::ignore = file.get<document_api_test::point>("other");
    FAIL("get() did not throw");
  }
  catch(const arude::config::exception_t& error)
  {
    CHECK(error.data() == arude::config::config_error::invalid_version);
    CHECK(error.str().contains("'other'"));
    CHECK(error.str().contains('7'));
  }
}

TEST_CASE("an entry that is not a section is invalid_payload, even to contains()", "[config][document]")
{
  const auto [format, text] = GENERATE(from_range(document_api_test::scalar_entry()));
  INFO(config_test::name_of(format));
  const auto file = arude::config::document::parse(text, format);

  CHECK(
    config_test::error_of([&] -> void { std::ignore = file.contains("scalar"); }) ==
    arude::config::config_error::invalid_payload);
  CHECK(
    config_test::error_of([&] -> void { std::ignore = file.version("scalar"); }) ==
    arude::config::config_error::invalid_payload);
  CHECK(
    config_test::error_of([&] -> void { std::ignore = file.get<document_api_test::point>("scalar"); }) ==
    arude::config::config_error::invalid_payload);
}

TEST_CASE("set() adds a section at its type's version", "[config][document]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = arude::config::document{format};

  file.set("point", document_api_test::point{.x = 3, .y = -4});

  CHECK(file.contains("point"));
  CHECK(file.version("point") == 1);
  CHECK(file.get<document_api_test::point>("point") == document_api_test::point{.x = 3, .y = -4});
}

TEST_CASE("set() replaces a section and leaves the others alone", "[config][document]")
{
  const auto [format, text] = GENERATE(from_range(document_api_test::two_sections()));
  INFO(config_test::name_of(format));
  auto file = arude::config::document::parse(text, format);

  file.set("point", document_api_test::point{.x = 10, .y = 20});
  const auto reread = arude::config::document::parse(file.to_string(), format);

  CHECK(reread.get<document_api_test::point>("point") == document_api_test::point{.x = 10, .y = 20});
  CHECK(reread.version("other") == 7);
  CHECK(file.to_string().contains("kept"));
}

TEST_CASE("set() replaces an older section with the newer version", "[config][document]")
{
  const auto [format, text] = GENERATE(from_range(document_api_test::two_sections()));
  INFO(config_test::name_of(format));
  auto file = arude::config::document::parse(text, format);

  file.set("point", document_api_test::point_v2{.x = 5});

  CHECK(file.version("point") == 2);
  CHECK(
    config_test::error_of([&] -> void { std::ignore = file.get<document_api_test::point>("point"); }) ==
    arude::config::config_error::invalid_version);
}

TEST_CASE("set() refuses to replace a newer section and leaves the document as it was", "[config][document]")
{
  const auto [format, text] = GENERATE(from_range(document_api_test::two_sections()));
  INFO(config_test::name_of(format));
  auto file = arude::config::document::parse(text, format);
  const auto before = file.to_string();

  CHECK(
    config_test::error_of([&] -> void { file.set("other", document_api_test::point{}); }) ==
    arude::config::config_error::invalid_version);
  CHECK(file.to_string() == before);
}

TEST_CASE("set() replaces a section that has no valid version", "[config][document]")
{
  auto file =
    arude::config::document::parse("[point]\nversion = \"broken\"\nx = 1\n", arude::config::file_format::toml);

  file.set("point", document_api_test::point{.x = 2});

  CHECK(file.get<document_api_test::point>("point") == document_api_test::point{.x = 2});
}

TEST_CASE("erase() removes one section and reports whether there was one", "[config][document]")
{
  const auto [format, text] = GENERATE(from_range(document_api_test::two_sections()));
  INFO(config_test::name_of(format));
  auto file = arude::config::document::parse(text, format);

  CHECK(file.erase("point"));
  CHECK_FALSE(file.contains("point"));
  CHECK(file.contains("other"));
  CHECK_FALSE(file.erase("point"));
  CHECK_FALSE(file.erase("missing"));
  CHECK_FALSE(arude::config::document::parse(file.to_string(), format).contains("point"));
}

TEST_CASE("a copy is deep and keeps the format and the comments", "[config][document]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto original = arude::config::document{format};
  original.set("point", document_api_test::point{.x = 1});

  auto copy = original;
  copy.set("point", document_api_test::point{.x = 2});
  copy.set("added", document_api_test::point{});

  CHECK(copy.format() == format);
  CHECK(original.get<document_api_test::point>("point").x == 1);
  CHECK_FALSE(original.contains("added"));
  CHECK(copy.get<document_api_test::point>("point").x == 2);
}

TEST_CASE("copy assignment replaces the content and the format", "[config][document]")
{
  const auto commented =
    arude::config::document::parse("# Kept.\n[point]\nversion = 1\nx = 1\ny = 1\n", arude::config::file_format::toml);
  auto target = arude::config::document{arude::config::file_format::json};
  target.set("gone", document_api_test::point{});

  target = commented;

  CHECK(target.format() == arude::config::file_format::toml);
  CHECK_FALSE(target.contains("gone"));
  CHECK(target.to_string().contains("# Kept."));
  CHECK(target.to_string() == commented.to_string());
}

TEST_CASE("self-assignment leaves a document as it was", "[config][document]")
{
  auto file = arude::config::document{arude::config::file_format::xml};
  file.set("point", document_api_test::point{.x = 9});
  const auto before = file.to_string();
  const auto& alias = file;

  file = alias;

  CHECK(file.to_string() == before);
}

TEST_CASE("a move carries the content and the format", "[config][document]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto source = arude::config::document{format};
  source.set("point", document_api_test::point{.x = 4});

  auto moved = std::move(source);
  CHECK(moved.format() == format);
  CHECK(moved.get<document_api_test::point>("point").x == 4);

  auto assigned = arude::config::document{arude::config::file_format::toml};
  assigned = std::move(moved);
  CHECK(assigned.format() == format);
  CHECK(assigned.get<document_api_test::point>("point").x == 4);
}

TEST_CASE("a moved-from document can be assigned to again", "[config][document]")
{
  auto source = arude::config::document{arude::config::file_format::toml};
  const auto target = std::move(source);

  source = arude::config::document{arude::config::file_format::json}; // NOLINT(bugprone-use-after-move)
  source.set("point", document_api_test::point{.x = 1});

  CHECK(source.format() == arude::config::file_format::json);
  CHECK(source.get<document_api_test::point>("point").x == 1);
  CHECK(target.format() == arude::config::file_format::toml);
}

TEST_CASE("config_error formats as its name", "[config][document]")
{
  CHECK(std::format("{}", arude::config::config_error::not_found) == "not_found");
  CHECK(std::format("{}", arude::config::config_error::io_error) == "io_error");
  CHECK(std::format("{}", arude::config::config_error::invalid_payload) == "invalid_payload");
  CHECK(std::format("{}", arude::config::config_error::invalid_version) == "invalid_version");
  CHECK(std::format("{}", arude::config::config_error::unsupported_format) == "unsupported_format");
}

TEST_CASE("a moved-from document is an empty one in the same format", "[config][document]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto source = arude::config::document{format};
  source.set("point", document_api_test::point{.x = 1});
  const auto target = std::move(source);

  // NOLINTBEGIN(bugprone-use-after-move): using the moved-from document is what is tested.
  CHECK(source.format() == format);
  CHECK_FALSE(source.contains("point"));
  CHECK_FALSE(source.version("point").has_value());
  CHECK_FALSE(source.erase("point"));
  CHECK(source.get_or_default<document_api_test::point>("point") == document_api_test::point{});
  CHECK(
    config_test::error_of([&] -> void { std::ignore = source.get<document_api_test::point>("point"); }) ==
    arude::config::config_error::not_found);
  CHECK(source.to_string() == arude::config::document{format}.to_string());

  const auto copy = source;
  CHECK(copy.to_string() == source.to_string());
  auto assigned = arude::config::document{format};
  assigned.set("other", document_api_test::point{});
  assigned = source;
  CHECK_FALSE(assigned.contains("other"));

  source.set("point", document_api_test::point{.x = 2});
  CHECK(source.get<document_api_test::point>("point").x == 2);
  // NOLINTEND(bugprone-use-after-move)
  CHECK(target.get<document_api_test::point>("point").x == 1);
}

TEST_CASE("every error names the caller's line, not the library's", "[config][document]")
{
  auto file = arude::config::document::parse("scalar = 1\n[newer]\nversion = 9\n", arude::config::file_format::toml);
  const auto at_caller = [](const auto& call) -> bool
  {
    try
    {
      call();
    }
    catch(const arude::config::exception_t& error)
    {
      return std::string_view{error.where().file_name()}.contains("test_document_api.cpp");
    }
    return false;
  };

  CHECK(at_caller([] -> void { std::ignore = arude::config::document::parse("[", arude::config::file_format::toml); }));
  CHECK(at_caller([&] -> void { std::ignore = file.contains("scalar"); }));
  CHECK(at_caller([&] -> void { std::ignore = file.version("scalar"); }));
  CHECK(at_caller([&] -> void { std::ignore = file.get<document_api_test::point>("missing"); }));
  CHECK(at_caller([&] -> void { std::ignore = file.get<document_api_test::point>("newer"); }));
  CHECK(at_caller([&] -> void { std::ignore = file.get_or_default<document_api_test::point>("scalar"); }));
  CHECK(at_caller([&] -> void { file.set("newer", document_api_test::point{}); }));
}

TEST_CASE("an error keeps its message and error when it is reported at the caller", "[config][document]")
{
  try
  {
    std::ignore = arude::config::document::parse("{", arude::config::file_format::json);
    FAIL("parse() did not throw");
  }
  catch(const arude::config::exception_t& error)
  {
    CHECK(error.data() == arude::config::config_error::invalid_payload);
    CHECK(error.str().contains("invalid JSON"));
  }
}
