///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// What each format keeps of a file when one section is rewritten: the other
/// sections, the comments, and the spelling of values that did not change.
///

#include "arude/config/document.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace preservation_test
{
namespace
{

///
/// The section each test rewrites.
///
struct owned
{
  static constexpr auto version = std::uint32_t{1};

  std::int64_t count = 0;
  std::string label;
};

///
/// A section holding a struct, written as a nested table.
///
struct nested
{
  ///
  /// The nested part.
  ///
  struct part
  {
    std::int64_t size = 0;
  };

  static constexpr auto version = std::uint32_t{1};

  part inner;
  std::int64_t after = 0;
};

///
/// \param text Text to search.
/// \param first Text expected first.
/// \param second Text expected after it.
/// \return Whether both are there, first ahead of second.
///
auto in_order(const std::string_view text, const std::string_view first, const std::string_view second) -> bool
{
  const auto at = text.find(first);
  return at != std::string_view::npos && text.find(second, at + first.size()) != std::string_view::npos;
}

inline constexpr auto toml_text = std::string_view{R"(# File header.

# About foreign.
[foreign]
version = 3
flags = 0o755
mask = 0xff
when = 1979-05-27
path = 'C:\literal'
list = [1, 2, 3]

# About owned.
[owned]
version = 1
# About count.
count = 0x10
# About label.
label = 'kept'
)"};

inline constexpr auto json_text = std::string_view{R"(// File header.
{
  // About foreign.
  "foreign": {
    "version": 3,
    // About flags.
    "flags": 493
  },
  // About owned.
  "owned": {
    "version": 1,
    // About count.
    "count": 16,
    // About label.
    "label": "kept"
  }
}
)"};

inline constexpr auto xml_text = std::string_view{R"(<?xml version="1.0" encoding="UTF-8"?>
<!-- File header. -->
<config>
  <!-- About foreign. -->
  <foreign kind="other">
    <version>3</version>
    <flags>493</flags>
    <!-- End of foreign. -->
  </foreign>
  <!-- About owned. -->
  <owned>
    <version>1</version>
    <!-- About count. -->
    <count>16</count>
    <!-- About label. -->
    <label>kept</label>
    <!-- End of owned. -->
  </owned>
</config>
)"};

} // namespace
} // namespace preservation_test

TEST_CASE("TOML keeps the other sections, the comments and the spelling of values", "[config][preservation]")
{
  auto file = arude::config::document::parse(preservation_test::toml_text, arude::config::file_format::toml);

  file.set("owned", preservation_test::owned{.count = 32, .label = "kept"});
  const auto text = file.to_string();
  INFO(text);

  CHECK(text.contains("# File header."));
  CHECK(text.contains("# About foreign."));
  CHECK(text.contains("# About owned."));
  CHECK(text.contains("# About count."));
  CHECK(text.contains("# About label."));
  CHECK(text.contains("flags = 0o755"));
  CHECK(text.contains("mask = 0xff"));
  CHECK(text.contains("when = 1979-05-27"));
  CHECK(text.contains(R"(path = 'C:\literal')"));
  CHECK(text.contains("count = 0x20"));
  CHECK(text.contains("label = 'kept'"));
  CHECK(preservation_test::in_order(text, "[foreign]", "[owned]"));
  CHECK(preservation_test::in_order(text, "count", "label"));
}

TEST_CASE(
  "TOML writes a changed string in its own quotes, and a negative hex number in decimal", "[config][preservation]")
{
  auto file = arude::config::document::parse(preservation_test::toml_text, arude::config::file_format::toml);

  file.set("owned", preservation_test::owned{.count = -1, .label = "changed"});
  const auto text = file.to_string();
  INFO(text);

  CHECK(text.contains("count = -1"));
  CHECK(text.contains("changed"));
  CHECK(
    arude::config::document::parse(text, arude::config::file_format::toml)
      .get<preservation_test::owned>("owned")
      .label == "changed");
}

TEST_CASE("TOML keeps a section written as an inline table inline", "[config][preservation]")
{
  auto file = arude::config::document::parse(
    "owned = { version = 1, count = 1, label = \"a\" }\n", arude::config::file_format::toml);

  file.set("owned", preservation_test::owned{.count = 2, .label = "b"});
  const auto text = file.to_string();
  INFO(text);

  CHECK_FALSE(text.contains("[owned]"));
  CHECK(text.contains("owned = {"));
  CHECK(
    arude::config::document::parse(text, arude::config::file_format::toml)
      .get<preservation_test::owned>("owned")
      .count == 2);
}

TEST_CASE("TOML adds a new section after the others", "[config][preservation]")
{
  auto file = arude::config::document::parse(preservation_test::toml_text, arude::config::file_format::toml);

  file.set("added", preservation_test::owned{.count = 1, .label = "new"});
  const auto text = file.to_string();
  INFO(text);

  CHECK(preservation_test::in_order(text, "[owned]", "[added]"));
}

TEST_CASE("TOML writes a nested struct as a table under its section", "[config][preservation]")
{
  auto file = arude::config::document{arude::config::file_format::toml};

  file.set("nested", preservation_test::nested{.inner = {.size = 4}, .after = 5});
  const auto text = file.to_string();
  INFO(text);

  CHECK(text.contains("[nested.inner]"));
  CHECK(preservation_test::in_order(text, "after = 5", "[nested.inner]"));
}

TEST_CASE("TOML erasing a section takes its comments with it", "[config][preservation]")
{
  auto file = arude::config::document::parse(preservation_test::toml_text, arude::config::file_format::toml);

  file.erase("owned");
  const auto text = file.to_string();
  INFO(text);

  CHECK_FALSE(text.contains("About owned."));
  CHECK_FALSE(text.contains("About count."));
  CHECK(text.contains("# About foreign."));
}

TEST_CASE("TOML writes the same text when nothing changed", "[config][preservation]")
{
  const auto once =
    arude::config::document::parse(preservation_test::toml_text, arude::config::file_format::toml).to_string();

  CHECK(arude::config::document::parse(once, arude::config::file_format::toml).to_string() == once);
}

TEST_CASE("JSON keeps the other sections and the comments", "[config][preservation]")
{
  auto file = arude::config::document::parse(preservation_test::json_text, arude::config::file_format::json);

  file.set("owned", preservation_test::owned{.count = 32, .label = "changed"});
  const auto text = file.to_string();
  INFO(text);

  CHECK(text.contains("// File header."));
  CHECK(text.contains("// About foreign."));
  CHECK(text.contains("// About flags."));
  CHECK(text.contains("// About owned."));
  CHECK(text.contains("// About count."));
  CHECK(text.contains("// About label."));
  CHECK(text.contains("493"));
  CHECK(text.contains("32"));
  CHECK(text.contains("changed"));
}

TEST_CASE("JSON writes the keys of an object sorted by name", "[config][preservation]")
{
  auto file = arude::config::document{arude::config::file_format::json};

  file.set("zebra", preservation_test::owned{});
  file.set("apple", preservation_test::owned{});
  const auto text = file.to_string();
  INFO(text);

  CHECK(preservation_test::in_order(text, "apple", "zebra"));
  CHECK(preservation_test::in_order(text, "count", "label"));
}

TEST_CASE("JSON writes the same text when nothing changed", "[config][preservation]")
{
  const auto once =
    arude::config::document::parse(preservation_test::json_text, arude::config::file_format::json).to_string();

  CHECK(arude::config::document::parse(once, arude::config::file_format::json).to_string() == once);
}

TEST_CASE("XML keeps the other sections, their attributes and every comment", "[config][preservation]")
{
  auto file = arude::config::document::parse(preservation_test::xml_text, arude::config::file_format::xml);

  file.set("owned", preservation_test::owned{.count = 32, .label = "changed"});
  const auto text = file.to_string();
  INFO(text);

  CHECK(text.contains("<!-- File header. -->"));
  CHECK(text.contains("<!-- About foreign. -->"));
  CHECK(text.contains("<!-- End of foreign. -->"));
  CHECK(text.contains(R"(<foreign kind="other">)"));
  CHECK(text.contains("<!-- About owned. -->"));
  CHECK(text.contains("<!-- End of owned. -->"));
  CHECK(preservation_test::in_order(text, "<!-- About count. -->", "<count>32</count>"));
  CHECK(preservation_test::in_order(text, "<!-- About label. -->", "<label>changed</label>"));
  CHECK(preservation_test::in_order(text, "<foreign", "<owned>"));
}

TEST_CASE("XML adds a new section after the others", "[config][preservation]")
{
  auto file = arude::config::document::parse(preservation_test::xml_text, arude::config::file_format::xml);

  file.set("added", preservation_test::owned{});

  CHECK(preservation_test::in_order(file.to_string(), "</owned>", "<added>"));
}

TEST_CASE("XML reads a section whatever its root element is called, and ignores attributes", "[config][preservation]")
{
  const auto file = arude::config::document::parse(
    R"(<settings lang="en"><owned id="1"><version>1</version><count unit="x">7</count>)"
    R"(<label><![CDATA[<raw>]]></label></owned></settings>)",
    arude::config::file_format::xml);

  const auto owned = file.get<preservation_test::owned>("owned");

  CHECK(owned.count == 7);
  CHECK(owned.label == "<raw>");
}

TEST_CASE("XML writes the same text when nothing changed", "[config][preservation]")
{
  const auto once =
    arude::config::document::parse(preservation_test::xml_text, arude::config::file_format::xml).to_string();

  CHECK(arude::config::document::parse(once, arude::config::file_format::xml).to_string() == once);
}

TEST_CASE("XML erasing a section takes the comments in front of it, and no others", "[config][preservation]")
{
  auto file = arude::config::document::parse(preservation_test::xml_text, arude::config::file_format::xml);

  CHECK(file.erase("owned"));
  const auto text = file.to_string();
  INFO(text);

  CHECK_FALSE(text.contains("About owned."));
  CHECK_FALSE(text.contains("About count."));
  CHECK_FALSE(text.contains("<owned>"));
  CHECK(text.contains("<!-- About foreign. -->"));
  CHECK(text.contains("<!-- End of foreign. -->"));
  CHECK(text.contains("<!-- File header. -->"));
}

TEST_CASE("XML erasing the first section keeps a comment that is not next to it", "[config][preservation]")
{
  auto file = arude::config::document::parse(
    "<config><!-- About first. --><first/><!-- Between. --><x/><!-- About second. --><second/></config>",
    arude::config::file_format::xml);

  file.erase("second");
  const auto text = file.to_string();
  INFO(text);

  CHECK_FALSE(text.contains("About second."));
  CHECK(text.contains("Between."));
  CHECK(text.contains("About first."));
}
