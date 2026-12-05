///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// How deep a file may nest: as deep as detail::max_depth and no deeper, and a
/// hostile file nested far deeper is refused rather than overflowing the stack.
///
/// The level of a value is the length of its path from the top of the file:
/// section "a" is at level 1, its field "x" at level 2, and so on.
///

#include "helpers/config_test.hpp"

#include "arude/config/config_error.hpp"
#include "arude/config/detail/backend.hpp"
#include "arude/config/document.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// The types in a named namespace: reflect-cpp cannot read a recursive type
// with internal linkage.
namespace nesting_tree_test
{

///
/// A tree, which nests as deep as its value does: each node is a level, and
/// its children another.
///
struct node
{
  std::vector<node> children;
};

///
/// A section holding a tree.
///
struct tree
{
  static constexpr auto version = std::uint32_t{1};

  node root;
};

namespace
{

///
/// \return A chain of nodes, count long.
///
auto chain(const std::size_t count) -> tree
{
  auto deepest = node{};
  for(auto i = std::size_t{1}; i < count; ++i)
  {
    auto parent = node{};
    parent.children.push_back(std::move(deepest));
    deepest = std::move(parent);
  }
  return {.root = std::move(deepest)};
}

///
/// \return How many nodes long the chain from value's root is.
///
auto length(const tree& value) -> std::size_t
{
  auto count = std::size_t{1};
  for(const auto* current = &value.root; !current->children.empty(); current = &current->children.front())
  {
    ++count;
  }
  return count;
}

} // namespace

} // namespace nesting_tree_test

namespace nesting_test
{
namespace
{

using arude::config::detail::max_depth;

///
/// Far deeper than any stack holds, were each level a frame.
///
inline constexpr auto hostile_depth = std::size_t{100'000};

///
/// \return text, count times over.
///
auto repeat(const std::string_view text, const std::size_t count) -> std::string
{
  auto result = std::string{};
  result.reserve(text.size() * count);
  for(auto i = std::size_t{0}; i < count; ++i)
  {
    result += text;
  }
  return result;
}

///
/// \return The error parsing text in format throws, or nothing if it parses.
///
auto parse_error(const std::string& text, const arude::config::file_format format)
  -> std::optional<arude::config::config_error>
{
  return config_test::error_of([&text, format] -> void { std::ignore = arude::config::document::parse(text, format); });
}

///
/// One way a file can nest: it writes a file whose deepest value is at the
/// level it is given.
///
struct shape
{
  arude::config::file_format format = arude::config::file_format::toml;
  std::string_view name;
  std::function<auto(std::size_t)->std::string> build;
};

///
/// \return Section a, whose field x holds arrays down to a number at level.
///
auto toml_arrays(const std::size_t level) -> std::string
{
  return "[a]\nx = " + repeat("[", level - 2) + "1" + repeat("]", level - 2) + "\n";
}

///
/// \return Section a, whose field x holds inline tables down to a number at level.
///
auto toml_inline_tables(const std::size_t level) -> std::string
{
  return "[a]\nx = " + repeat("{y = ", level - 2) + "1" + repeat("}", level - 2) + "\n";
}

///
/// \return Section a, with a dotted key down to a number at level.
///
auto toml_dotted_key(const std::size_t level) -> std::string
{
  return "[a]\nx" + repeat(".y", level - 2) + " = 1\n";
}

///
/// \return A table header nesting tables below section a, then a number at level.
///
auto toml_table_header(const std::size_t level) -> std::string
{
  return "[a" + repeat(".b", level - 2) + "]\nz = 1\n";
}

///
/// \return An array-table header below section a, whose element holds a number at level.
///
auto toml_array_table_header(const std::size_t level) -> std::string
{
  return "[[a" + repeat(".b", level - 3) + "]]\nz = 1\n";
}

///
/// \return Section a, whose field x holds item elements down to a number at level.
///
auto xml_items(const std::size_t level) -> std::string
{
  return "<config><a><x>" + repeat("<item>", level - 2) + "1" + repeat("</item>", level - 2) + "</x></a></config>";
}

///
/// \return Section a, whose field x holds elements down to a number at level.
///
auto xml_elements(const std::size_t level) -> std::string
{
  return "<config><a><x>" + repeat("<y>", level - 2) + "1" + repeat("</y>", level - 2) + "</x></a></config>";
}

///
/// \return Section a, whose field x holds arrays down to a number at level.
///
auto json_arrays(const std::size_t level) -> std::string
{
  return R"({"a": {"x": )" + repeat("[", level - 2) + "1" + repeat("]", level - 2) + "}}";
}

///
/// \return Section a, whose field x holds objects down to a number at level.
///
auto json_objects(const std::size_t level) -> std::string
{
  return R"({"a": {"x": )" + repeat(R"({"y": )", level - 2) + "1" + repeat("}", level - 2) + "}}";
}

///
/// \return Every way each format nests.
///
auto shapes() -> std::vector<shape>
{
  using arude::config::file_format;
  return {
    {.format = file_format::toml,                .name = "arrays",             .build = toml_arrays},
    {.format = file_format::toml,         .name = "inline tables",      .build = toml_inline_tables},
    {.format = file_format::toml,          .name = "a dotted key",         .build = toml_dotted_key},
    {.format = file_format::toml,        .name = "a table header",       .build = toml_table_header},
    {.format = file_format::toml, .name = "an array-table header", .build = toml_array_table_header},
    {.format = file_format::json,                .name = "arrays",             .build = json_arrays},
    {.format = file_format::json,               .name = "objects",            .build = json_objects},
    { .format = file_format::xml,                 .name = "items",               .build = xml_items},
    { .format = file_format::xml,              .name = "elements",            .build = xml_elements},
  };
}

} // namespace
} // namespace nesting_test

TEST_CASE("a value as deep as max_depth is read, however the file nests", "[config][nesting]")
{
  for(const auto& [format, name, build] : nesting_test::shapes())
  {
    INFO(config_test::name_of(format) << ": " << name);
    const auto file = arude::config::document::parse(build(nesting_test::max_depth), format);
    CHECK(file.contains("a"));
  }
}

TEST_CASE("a value one level deeper than max_depth is refused, however the file nests", "[config][nesting]")
{
  for(const auto& [format, name, build] : nesting_test::shapes())
  {
    INFO(config_test::name_of(format) << ": " << name);
    const auto text = build(nesting_test::max_depth + 1);
    CHECK(nesting_test::parse_error(text, format) == arude::config::config_error::invalid_payload);
  }
}

TEST_CASE("a hostile file nested far deeper is refused without overflowing the stack", "[config][nesting]")
{
  for(const auto& [format, name, build] : nesting_test::shapes())
  {
    INFO(config_test::name_of(format) << ": " << name);
    const auto text = build(nesting_test::hostile_depth);
    CHECK(nesting_test::parse_error(text, format) == arude::config::config_error::invalid_payload);
  }
}

TEST_CASE("TOML reports the depth as the one error, not the errors that follow from it", "[config][nesting]")
{
  const auto text = nesting_test::toml_arrays(nesting_test::hostile_depth);
  try
  {
    std::ignore = arude::config::document::parse(text, arude::config::file_format::toml);
    FAIL("The document parsed.");
  }
  catch(const arude::config::exception_t& error)
  {
    CHECK_THAT(error.str(), Catch::Matchers::ContainsSubstring("nested too deeply"));
    CHECK_THAT(error.str(), !Catch::Matchers::ContainsSubstring("missing closing"));
  }
}

TEST_CASE("TOML refuses a file deeper than max_depth however its levels add up", "[config][nesting]")
{
  // Header keys, dotted keys, inline tables and arrays, none deep alone.
  static constexpr auto quarter = std::size_t{nesting_test::max_depth / 4};
  const auto text = "[a" +
                    nesting_test::repeat(".b", quarter) +
                    "]\nx" +
                    nesting_test::repeat(".y", quarter) +
                    " = " +
                    nesting_test::repeat("{z = ", quarter) +
                    nesting_test::repeat("[", quarter) +
                    "1" +
                    nesting_test::repeat("]", quarter) +
                    nesting_test::repeat("}", quarter) +
                    "\n";
  CHECK(
    nesting_test::parse_error(text, arude::config::file_format::toml) == arude::config::config_error::invalid_payload);
}

TEST_CASE("XML refuses a deep section whether or not it is read", "[config][nesting]")
{
  // The deep section is b; a, which a program would read, is shallow.
  const auto text = "<config><a><version>1</version></a><b><x>" +
                    nesting_test::repeat("<y>", nesting_test::max_depth) +
                    "1" +
                    nesting_test::repeat("</y>", nesting_test::max_depth) +
                    "</x></b></config>";
  CHECK(
    nesting_test::parse_error(text, arude::config::file_format::xml) == arude::config::config_error::invalid_payload);
}

// A chain of n nodes puts the root at level 2, below the section, and the
// last node's empty children array at level 2n + 1, which TOML reads only
// below max_depth.
TEST_CASE("set() writes a section as deep as every format reads back", "[config][nesting]")
{
  static constexpr auto longest = std::size_t{(nesting_test::max_depth - 2) / 2};
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = arude::config::document{format};
  file.set("tree", nesting_tree_test::chain(longest));
  const auto read = arude::config::document::parse(file.to_string(), format).get<nesting_tree_test::tree>("tree");
  CHECK(nesting_tree_test::length(read) == longest);
}

TEST_CASE("set() refuses a section too deep to read back, and leaves the document alone", "[config][nesting]")
{
  static constexpr auto too_long = std::size_t{((nesting_test::max_depth - 2) / 2) + 1};
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = arude::config::document{format};
  const auto before = file.to_string();
  CHECK(
    config_test::error_of([&file] -> void { file.set("tree", nesting_tree_test::chain(too_long)); }) ==
    arude::config::config_error::invalid_payload);
  CHECK(file.to_string() == before);
}

// In a single-part document the struct's fields are at level 1, a level
// higher than in a section, so its root node is at level 1 and the last
// node's children array at level 2n. TOML reads that array only below
// max_depth, which allows as long a chain as in a section.
TEST_CASE("set() in a single-part document writes as deep as every format reads back", "[config][nesting]")
{
  static constexpr auto longest = std::size_t{(nesting_test::max_depth - 1) / 2};
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = arude::config::document{format, arude::config::part_mode::single};
  file.set(nesting_tree_test::chain(longest));
  const auto read = arude::config::document::parse(file.to_string(), format, arude::config::part_mode::single)
                      .get<nesting_tree_test::tree>();
  CHECK(nesting_tree_test::length(read) == longest);
  CHECK(
    config_test::error_of([&file] -> void { file.set(nesting_tree_test::chain(longest + 1)); }) ==
    arude::config::config_error::invalid_payload);
}
