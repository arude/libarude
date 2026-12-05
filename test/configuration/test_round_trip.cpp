///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Every kind of field a section can hold, written to text and read back, in
/// every format.
///

#include "arude/config/config_error.hpp"
#include "arude/config/document.hpp"
#include "test/configuration/helpers/config_test.hpp"

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <rfl/Rename.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace round_trip_test
{

// Not in an anonymous namespace: reflect-cpp cannot count the fields of a
// struct with internal linkage that is held in a std::optional.

///
/// A section holding one field of type T.
///
template<typename T>
struct holder
{
  static constexpr auto version = std::uint32_t{1};

  auto operator==(const holder&) const -> bool = default;

  T value{};
};

///
/// An enum, which is written by name.
///
enum class colour : std::uint8_t
{
  red,
  green,
  dark_blue
};

///
/// The innermost of three nested structs.
///
struct leaf
{
  auto operator==(const leaf&) const -> bool = default;

  std::string name;
  std::int32_t weight = 0;
};

///
/// The middle of three nested structs.
///
struct branch
{
  auto operator==(const branch&) const -> bool = default;

  leaf first;
  std::vector<leaf> more;
  std::optional<leaf> spare;
};

///
/// A section whose nested structs come before its scalars, which TOML has to
/// reorder when it writes them.
///
struct tree
{
  static constexpr auto version = std::uint32_t{1};

  auto operator==(const tree&) const -> bool = default;

  branch trunk;
  std::vector<branch> limbs;
  std::int32_t age = 0;
  std::string species;
};

///
/// A section whose fields are written under other names.
///
struct renamed
{
  static constexpr auto version = std::uint32_t{1};

  rfl::Rename<"display-name", std::string> name;
  rfl::Rename<"Count", std::int32_t> count;
};

///
/// A struct with no fields.
///
struct nothing
{
  auto operator==(const nothing&) const -> bool = default;
};

namespace
{

///
/// \tparam T A section type.
/// \param format The format to write in.
/// \param value The section.
/// \return value written to text in format and read back.
///
template<typename T>
auto round_trip(const arude::config::file_format format, const T& value) -> T
{
  auto file = arude::config::document{format};
  file.set("section", value);
  const auto text = file.to_string();
  UNSCOPED_INFO(text);
  return arude::config::document::parse(text, format).get<T>("section");
}

} // namespace

} // namespace round_trip_test

TEMPLATE_TEST_CASE(
  "an integer field round-trips at both ends of its range",
  "[config][round_trip]",
  std::int8_t,
  std::uint8_t,
  std::int16_t,
  std::uint16_t,
  std::int32_t,
  std::uint32_t,
  std::int64_t)
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  const auto value = GENERATE(std::numeric_limits<TestType>::min(), TestType{0}, std::numeric_limits<TestType>::max());
  INFO(config_test::name_of(format));
  const auto section = round_trip_test::holder<TestType>{.value = value};

  CHECK(round_trip_test::round_trip(format, section) == section);
}

TEST_CASE("an unsigned 64-bit field round-trips up to the largest std::int64_t", "[config][round_trip]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  const auto section = round_trip_test::holder<std::uint64_t>{.value = std::numeric_limits<std::int64_t>::max()};

  CHECK(round_trip_test::round_trip(format, section) == section);
}

TEST_CASE("a floating point field round-trips", "[config][round_trip]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  const auto value = GENERATE(
    0.0,
    -0.0,
    0.1,
    -2.25,
    3.0,
    1e-10,
    1e300,
    std::numeric_limits<double>::infinity(),
    -std::numeric_limits<double>::infinity());
  INFO(config_test::name_of(format));
  INFO(value);
  const auto section = round_trip_test::holder<double>{.value = value};

  CHECK(round_trip_test::round_trip(format, section) == section);
}

TEST_CASE("a double with more than six significant digits round-trips", "[config][round_trip]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  const auto value = GENERATE(123456.789, 1234567.0, 3.14159265358979, -0.000123456789, 98765432101234.0);
  INFO(config_test::name_of(format));
  INFO(value);
  const auto section = round_trip_test::holder<double>{.value = value};

  CHECK(round_trip_test::round_trip(format, section) == section);
}

TEST_CASE("TOML and XML round-trip every double exactly", "[config][round_trip]")
{
  const auto format = GENERATE(arude::config::file_format::toml, arude::config::file_format::xml);
  const auto value = GENERATE(
    0.1 + 0.2,
    1.0 / 3.0,
    std::numeric_limits<double>::max(),
    std::numeric_limits<double>::min(),
    std::numeric_limits<double>::denorm_min(),
    std::numeric_limits<double>::lowest(),
    9007199254740993.0);
  INFO(config_test::name_of(format));
  INFO(value);
  const auto section = round_trip_test::holder<double>{.value = value};

  CHECK(round_trip_test::round_trip(format, section) == section);
}

TEST_CASE("TOML reads every spelling of a decimal float", "[config][round_trip]")
{
  // The libarude reader replaces toml11's, which fails on libc++ for a
  // subnormal; these are the spellings TOML allows it to be handed.
  const auto [text, expected] = GENERATE(
    std::tuple{"1.5", 1.5},
    std::tuple{"+1.5", 1.5},
    std::tuple{"-1.5", -1.5},
    std::tuple{"1_000.25", 1000.25},
    std::tuple{"6.25e2", 625.0},
    std::tuple{"6.25E+2", 625.0},
    std::tuple{"+25e-2", 0.25},
    std::tuple{"-0.0", -0.0},
    std::tuple{"5e-324", std::numeric_limits<double>::denorm_min()},
    std::tuple{"2.2250738585072014e-308", std::numeric_limits<double>::min()},
    std::tuple{"1.7976931348623157e308", std::numeric_limits<double>::max()});
  INFO(text);
  const auto file = arude::config::document::parse(
    std::format("[section]\nversion = 1\nvalue = {}\n", text), arude::config::file_format::toml);

  const auto value = file.get<round_trip_test::holder<double>>("section").value;

  CHECK(value == expected);
  CHECK(std::signbit(value) == std::signbit(expected));
}

TEST_CASE("TOML refuses a float too large for a double", "[config][round_trip]")
{
  CHECK(
    config_test::error_of(
      [] -> void
      {
        std::ignore =
          arude::config::document::parse("[section]\nversion = 1\nvalue = 1e400\n", arude::config::file_format::toml);
      }) == arude::config::config_error::invalid_payload);
}

TEST_CASE("TOML writes a double with no more digits than it needs", "[config][round_trip]")
{
  auto file = arude::config::document{arude::config::file_format::toml};

  file.set("a", round_trip_test::holder<double>{.value = 0.1});
  file.set("b", round_trip_test::holder<double>{.value = 100.0});
  file.set("c", round_trip_test::holder<double>{.value = 1e22});
  const auto text = file.to_string();
  INFO(text);

  CHECK(text.contains("value = 0.1\n"));
  CHECK(text.contains("value = 100.0\n"));
  CHECK(text.contains("value = 1e+22\n"));
}

TEST_CASE("a float field round-trips", "[config][round_trip]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  const auto value = GENERATE(0.1F, -1.5F, 3.4e38F);
  INFO(config_test::name_of(format));
  const auto section = round_trip_test::holder<float>{.value = value};

  CHECK(round_trip_test::round_trip(format, section) == section);
}

TEST_CASE("a boolean field round-trips", "[config][round_trip]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  const auto value = GENERATE(true, false);
  INFO(config_test::name_of(format));
  const auto section = round_trip_test::holder<bool>{.value = value};

  CHECK(round_trip_test::round_trip(format, section) == section);
}

TEST_CASE("a string field round-trips whatever it holds", "[config][round_trip]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  const auto value = GENERATE(
    as<std::string>{},
    "",
    "plain",
    "with spaces",
    " padded ",
    "quote \" and ' apostrophe",
    "back\\slash",
    "line\nbreak",
    "tab\there",
    "<tag> & ]]>",
    "# not a comment",
    "// nor this",
    "<!-- nor this -->",
    "ünïcödé, 日本語, 😀",
    "true",
    "42",
    "[section]",
    " ",
    "\n",
    " \t ");
  INFO(config_test::name_of(format));
  INFO(value);
  const auto section = round_trip_test::holder<std::string>{.value = value};

  CHECK(round_trip_test::round_trip(format, section) == section);
}

TEST_CASE("an enum field round-trips and is written by name", "[config][round_trip]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  const auto section = round_trip_test::holder<round_trip_test::colour>{.value = round_trip_test::colour::dark_blue};
  auto file = arude::config::document{format};

  file.set("section", section);

  CHECK(file.to_string().contains("dark_blue"));
  CHECK(round_trip_test::round_trip(format, section) == section);
}

TEST_CASE("an enum field refuses a name it does not have", "[config][round_trip]")
{
  const auto file =
    arude::config::document::parse("[section]\nversion = 1\nvalue = \"purple\"\n", arude::config::file_format::toml);

  CHECK(
    config_test::error_of(
      [&] -> void { std::ignore = file.get<round_trip_test::holder<round_trip_test::colour>>("section"); }) ==
    arude::config::config_error::invalid_payload);
}

TEST_CASE("an optional field round-trips present, empty and absent", "[config][round_trip]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  const auto value =
    GENERATE(std::optional<std::string>{}, std::optional<std::string>{""}, std::optional<std::string>{"set"});
  INFO(config_test::name_of(format));
  const auto section = round_trip_test::holder<std::optional<std::string>>{.value = value};

  CHECK(round_trip_test::round_trip(format, section) == section);
}

TEST_CASE("an optional struct round-trips present and absent", "[config][round_trip]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  const auto value = GENERATE(
    std::optional<round_trip_test::leaf>{
  },
    std::optional<round_trip_test::leaf>{round_trip_test::leaf{}},
    std::optional<round_trip_test::leaf>{round_trip_test::leaf{.name = "n", .weight = 1}});
  INFO(config_test::name_of(format));
  const auto section = round_trip_test::holder<std::optional<round_trip_test::leaf>>{.value = value};

  CHECK(round_trip_test::round_trip(format, section) == section);
}

TEST_CASE("a missing required field is invalid_payload, a missing optional one is nothing", "[config][round_trip]")
{
  const auto file = arude::config::document::parse("[section]\nversion = 1\n", arude::config::file_format::toml);

  CHECK(
    config_test::error_of([&] -> void { std::ignore = file.get<round_trip_test::holder<int>>("section"); }) ==
    arude::config::config_error::invalid_payload);
  CHECK_FALSE(file.get<round_trip_test::holder<std::optional<int>>>("section").value.has_value());
}

TEST_CASE("a vector of scalars round-trips empty, with one element and with several", "[config][round_trip]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  const auto value = GENERATE(
    std::vector<std::string>{},
    std::vector<std::string>{""},
    std::vector<std::string>{"a"},
    std::vector<std::string>{"a", "", "c"});
  INFO(config_test::name_of(format));
  const auto section = round_trip_test::holder<std::vector<std::string>>{.value = value};

  CHECK(round_trip_test::round_trip(format, section) == section);
}

TEST_CASE("nested vectors round-trip", "[config][round_trip]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  const auto value = GENERATE(
    std::vector<std::vector<int>>{
  },
    std::vector<std::vector<int>>{{}},
    std::vector<std::vector<int>>{{1, 2}, {}, {3}});
  INFO(config_test::name_of(format));
  const auto section = round_trip_test::holder<std::vector<std::vector<int>>>{.value = value};

  CHECK(round_trip_test::round_trip(format, section) == section);
}

TEST_CASE("a fixed-size array round-trips", "[config][round_trip]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  const auto section = round_trip_test::holder<std::array<std::int32_t, 3>>{
    .value = {7, -8, 9}
  };

  CHECK(round_trip_test::round_trip(format, section) == section);
}

TEST_CASE("nested structs round-trip, before or after the scalars", "[config][round_trip]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  const auto full = round_trip_test::tree{
    .trunk =
      {.first = {.name = "a", .weight = 1},
              .more = {{.name = "b", .weight = 2}, {}},
              .spare = round_trip_test::leaf{.name = "c", .weight = 3}},
    .limbs = {{}, {.first = {.name = "d", .weight = 4}, .more = {}, .spare = std::nullopt}},
    .age = 120,
    .species = "oak"
  };
  const auto section = GENERATE_COPY(round_trip_test::tree{}, full);

  CHECK(round_trip_test::round_trip(format, section) == section);
}

TEST_CASE("a struct with no fields and a vector of them round-trip", "[config][round_trip]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  const auto single = round_trip_test::holder<round_trip_test::nothing>{};
  const auto several = round_trip_test::holder<std::vector<round_trip_test::nothing>>{
    .value = {{}, {}}
  };

  CHECK(round_trip_test::round_trip(format, single) == single);
  CHECK(round_trip_test::round_trip(format, several) == several);
}

TEST_CASE("a map with string keys round-trips", "[config][round_trip]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  const auto value = GENERATE(
    std::map<std::string, std::int32_t>{
  },
    std::map<std::string, std::int32_t>{{"alpha", 1}, {"beta", -2}});
  INFO(config_test::name_of(format));
  const auto section = round_trip_test::holder<std::map<std::string, std::int32_t>>{.value = value};

  CHECK(round_trip_test::round_trip(format, section) == section);
}

TEST_CASE("a path field round-trips as text", "[config][round_trip]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  const auto section = round_trip_test::holder<std::filesystem::path>{.value = "logs/app/today.log"};

  CHECK(round_trip_test::round_trip(format, section) == section);
}

TEST_CASE("renamed fields are written and read under their new names", "[config][round_trip]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  const auto section = round_trip_test::renamed{.name = "shown", .count = 3};
  auto file = arude::config::document{format};

  file.set("section", section);

  CHECK(file.to_string().contains("display-name"));
  CHECK(file.to_string().contains("Count"));
  const auto read = round_trip_test::round_trip(format, section);
  CHECK(read.name.value() == "shown");
  CHECK(read.count.value() == 3);
}

TEST_CASE("a section name round-trips in every format that can hold it", "[config][round_trip]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  const auto name = GENERATE(as<std::string>{}, "simple", "with_underscore", "with-dash", "with.dot", "Mixed9");
  INFO(config_test::name_of(format));
  INFO(name);
  auto file = arude::config::document{format};

  file.set(name, round_trip_test::holder<int>{.value = 5});
  const auto reread = arude::config::document::parse(file.to_string(), format);

  CHECK(reread.contains(name));
  CHECK(reread.get<round_trip_test::holder<int>>(name).value == 5);
}

TEST_CASE("a section name XML cannot hold is refused there and kept by TOML and JSON", "[config][round_trip]")
{
  const auto name = GENERATE(as<std::string>{}, "with space", "9starts_with_digit", "", "a:b");
  INFO(name);

  for(const auto format : {arude::config::file_format::toml, arude::config::file_format::json})
  {
    auto file = arude::config::document{format};
    file.set(name, round_trip_test::holder<int>{.value = 1});
    CHECK(arude::config::document::parse(file.to_string(), format).get<round_trip_test::holder<int>>(name).value == 1);
  }

  auto xml = arude::config::document{arude::config::file_format::xml};
  const auto before = xml.to_string();
  CHECK(
    config_test::error_of([&] -> void { xml.set(name, round_trip_test::holder<int>{}); }) ==
    arude::config::config_error::invalid_payload);
  CHECK(xml.to_string() == before);
}

TEST_CASE("a field named version is refused and the document is left alone", "[config][round_trip]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = arude::config::document{format};
  const auto before = file.to_string();

  CHECK(
    config_test::error_of(
      [&] -> void { file.set("clash", round_trip_test::holder<rfl::Rename<"version", std::int32_t>>{}); }) ==
    arude::config::config_error::invalid_payload);
  CHECK(file.to_string() == before);
}

TEST_CASE("an unsigned value larger than the largest std::int64_t is refused, not written", "[config][round_trip]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = arude::config::document{format};
  const auto before = file.to_string();
  const auto too_large = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) + 1;

  CHECK(
    config_test::error_of(
      [&] -> void { file.set("section", round_trip_test::holder<std::uint64_t>{.value = too_large}); }) ==
    arude::config::config_error::invalid_payload);
  CHECK(
    config_test::error_of(
      [&] -> void
      {
        file.set(
          "section",
          round_trip_test::holder<std::vector<std::uint64_t>>{
            .value = {1, std::numeric_limits<std::uint64_t>::max()}
        });
      }) == arude::config::config_error::invalid_payload);
  CHECK(file.to_string() == before);
}

TEST_CASE("the refusal names the field and the value", "[config][round_trip]")
{
  auto file = arude::config::document{arude::config::file_format::toml};

  try
  {
    file.set("big", round_trip_test::holder<std::uint64_t>{.value = std::numeric_limits<std::uint64_t>::max()});
    FAIL("set() did not throw");
  }
  catch(const arude::config::exception_t& error)
  {
    CHECK(error.str().contains("'big'"));
    CHECK(error.str().contains("'value'"));
    CHECK(error.str().contains("18446744073709551615"));
  }
}

TEST_CASE("an array with empty optionals round-trips in JSON", "[config][round_trip]")
{
  const auto section = round_trip_test::holder<std::vector<std::optional<std::int32_t>>>{
    .value = {1, std::nullopt, 3}
  };

  CHECK(round_trip_test::round_trip(arude::config::file_format::json, section) == section);
}

TEST_CASE("an array with empty optionals is refused by TOML and XML, which cannot hold them", "[config][round_trip]")
{
  const auto format = GENERATE(arude::config::file_format::toml, arude::config::file_format::xml);
  INFO(config_test::name_of(format));
  auto file = arude::config::document{format};
  const auto before = file.to_string();
  const auto section = round_trip_test::holder<std::vector<std::optional<std::int32_t>>>{
    .value = {1, std::nullopt, 3}
  };

  CHECK(
    config_test::error_of([&] -> void { file.set("section", section); }) ==
    arude::config::config_error::invalid_payload);
  CHECK(file.to_string() == before);

  const auto present = round_trip_test::holder<std::vector<std::optional<std::int32_t>>>{
    .value = {1, 2}
  };
  CHECK(round_trip_test::round_trip(format, present) == present);
}

TEST_CASE(
  "XML refuses a field or key that cannot be an element name, rather than write broken XML", "[config][round_trip]")
{
  const auto key = GENERATE(as<std::string>{}, "with space", "9digit", "", "a:b", "a<b");
  INFO(key);
  auto file = arude::config::document{arude::config::file_format::xml};
  const auto before = file.to_string();
  const auto section = round_trip_test::holder<std::map<std::string, std::int32_t>>{.value = {{key, 1}}};

  CHECK(
    config_test::error_of([&] -> void { file.set("section", section); }) ==
    arude::config::config_error::invalid_payload);
  CHECK(file.to_string() == before);

  for(const auto format : {arude::config::file_format::toml, arude::config::file_format::json})
  {
    CHECK(round_trip_test::round_trip(format, section) == section);
  }
}

TEST_CASE("XML refuses an object whose only key is item, which would read back as an array", "[config][round_trip]")
{
  auto file = arude::config::document{arude::config::file_format::xml};
  const auto section = round_trip_test::holder<std::map<std::string, std::int32_t>>{.value = {{"item", 1}}};

  CHECK(
    config_test::error_of([&] -> void { file.set("section", section); }) ==
    arude::config::config_error::invalid_payload);

  const auto with_others = round_trip_test::holder<std::map<std::string, std::int32_t>>{
    .value = {{"item", 1}, {"other", 2}}
  };
  CHECK(round_trip_test::round_trip(arude::config::file_format::xml, with_others) == with_others);
}

TEST_CASE("XML reads an element holding white space alone as an empty array, object or section", "[config][round_trip]")
{
  const auto file = arude::config::document::parse(
    R"(<config>
  <empty>
  </empty>
  <section>
    <version>1</version>
    <value>
    </value>
  </section>
  <other>
    <version>1</version>
    <value>
    </value>
  </other>
</config>
)",
    arude::config::file_format::xml);

  CHECK(file.get<round_trip_test::holder<std::vector<std::int32_t>>>("section").value.empty());
  CHECK(file.get<round_trip_test::holder<round_trip_test::nothing>>("other").value == round_trip_test::nothing{});
  CHECK(file.contains("empty"));
  CHECK_FALSE(file.version("empty").has_value());
}
