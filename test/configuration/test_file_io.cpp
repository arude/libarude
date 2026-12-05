///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Documents on disk: the format a file name implies, load(), and save().
///

#include "arude/config/config_error.hpp"
#include "arude/config/document.hpp"
#include "test/configuration/helpers/config_test.hpp"
#include "test/helpers/temp_directory.hpp"
#include "test/helpers/write_text.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>

namespace file_io_test
{
namespace
{

///
/// A small section.
///
struct entry
{
  static constexpr auto version = std::uint32_t{1};

  auto operator==(const entry&) const -> bool = default;

  std::int32_t number = 0;
  std::string text;
};

///
/// A file name and the format it implies.
///
struct named
{
  std::string_view name;
  arude::config::file_format format = arude::config::file_format::toml;
};

///
/// \param path A file.
/// \return Everything in it.
///
auto read_text(const std::filesystem::path& path) -> std::string
{
  auto stream = std::ifstream{path, std::ios::binary};
  return std::string{std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
}

} // namespace
} // namespace file_io_test

TEST_CASE("format_of() reads the extension, whatever its case", "[config][file]")
{
  const auto [name, format] = GENERATE(
    file_io_test::named{.name = "a.toml", .format = arude::config::file_format::toml},
    file_io_test::named{.name = "a.json", .format = arude::config::file_format::json},
    file_io_test::named{.name = "a.xml", .format = arude::config::file_format::xml},
    file_io_test::named{.name = "A.TOML", .format = arude::config::file_format::toml},
    file_io_test::named{.name = "a.Json", .format = arude::config::file_format::json},
    file_io_test::named{.name = "dir.xml/a.json", .format = arude::config::file_format::json},
    file_io_test::named{.name = "a.xml.toml", .format = arude::config::file_format::toml});
  INFO(name);

  CHECK(arude::config::document::format_of(name) == format);
}

TEST_CASE("format_of() refuses any other extension", "[config][file]")
{
  const auto name = GENERATE(
    std::string_view{"a.ini"},
    std::string_view{"a"},
    std::string_view{"a.toml.bak"},
    std::string_view{".toml"},
    std::string_view{"a.tom"},
    std::string_view{"dir.toml/a"});
  INFO(name);

  CHECK(
    config_test::error_of([&] -> void { std::ignore = arude::config::document::format_of(name); }) ==
    arude::config::config_error::unsupported_format);
}

TEST_CASE("load() of a missing file fails, or makes an empty document if asked to", "[config][file]")
{
  const auto extension = GENERATE(std::string_view{".toml"}, std::string_view{".json"}, std::string_view{".xml"});
  const auto directory = test_helpers::temp_directory{"arude_config_file_io_missing"};
  const auto path = directory.file(std::string{"missing"} + std::string{extension});

  CHECK(
    config_test::error_of([&] -> void { std::ignore = arude::config::document::load(path); }) ==
    arude::config::config_error::not_found);
  CHECK(
    config_test::error_of(
      [&] -> void { std::ignore = arude::config::document::load(path, arude::config::if_missing::fail); }) ==
    arude::config::config_error::not_found);

  const auto file = arude::config::document::load(path, arude::config::if_missing::create);
  CHECK(file.format() == arude::config::document::format_of(path));
  CHECK_FALSE(file.contains("entry"));
  CHECK_FALSE(std::filesystem::exists(path));
}

TEST_CASE("load() checks the extension before looking for the file", "[config][file]")
{
  const auto directory = test_helpers::temp_directory{"arude_config_file_io_extension"};
  const auto path = directory.file("settings.ini");

  CHECK(
    config_test::error_of(
      [&] -> void { std::ignore = arude::config::document::load(path, arude::config::if_missing::create); }) ==
    arude::config::config_error::unsupported_format);

  test_helpers::write_text(path, "[entry]\nversion = 1\n");
  CHECK(
    config_test::error_of([&] -> void { std::ignore = arude::config::document::load(path); }) ==
    arude::config::config_error::unsupported_format);
}

TEST_CASE("load() of a file that does not parse is invalid_payload", "[config][file]")
{
  const auto directory = test_helpers::temp_directory{"arude_config_file_io_broken"};
  const auto path = directory.file("broken.json");
  test_helpers::write_text(path, "{ not json");

  CHECK(
    config_test::error_of([&] -> void { std::ignore = arude::config::document::load(path); }) ==
    arude::config::config_error::invalid_payload);
}

TEST_CASE("load() of an empty file is an empty document", "[config][file]")
{
  const auto extension = GENERATE(std::string_view{".toml"}, std::string_view{".json"}, std::string_view{".xml"});
  const auto directory = test_helpers::temp_directory{"arude_config_file_io_empty"};
  const auto path = directory.file(std::string{"empty"} + std::string{extension});
  test_helpers::write_text(path, "");

  CHECK_FALSE(arude::config::document::load(path).contains("entry"));
}

TEST_CASE("save() and load() round-trip a document in every format", "[config][file]")
{
  const auto extension = GENERATE(std::string_view{".toml"}, std::string_view{".json"}, std::string_view{".xml"});
  const auto directory = test_helpers::temp_directory{"arude_config_file_io_round_trip"};
  const auto path = directory.file(std::string{"settings"} + std::string{extension});
  auto file = arude::config::document::load(path, arude::config::if_missing::create);

  file.set("entry", file_io_test::entry{.number = 7, .text = "saved"});
  file.save(path);

  CHECK(file_io_test::read_text(path) == file.to_string());
  CHECK(
    arude::config::document::load(path).get<file_io_test::entry>("entry") ==
    file_io_test::entry{.number = 7, .text = "saved"});
}

TEST_CASE("save() replaces an existing file and leaves no temporary file behind", "[config][file]")
{
  const auto directory = test_helpers::temp_directory{"arude_config_file_io_replace"};
  const auto path = directory.file("settings.toml");
  test_helpers::write_text(path, "# Hand written.\n[other]\nversion = 2\nkept = true\n");
  auto file = arude::config::document::load(path);

  file.set("entry", file_io_test::entry{.number = 1});
  file.save(path);
  const auto text = file_io_test::read_text(path);
  INFO(text);

  CHECK(text.contains("# Hand written."));
  CHECK(text.contains("kept = true"));
  CHECK(text.contains("[entry]"));
  auto count = 0;
  for([[maybe_unused]] const auto& item : std::filesystem::directory_iterator{directory.path()})
  {
    ++count;
  }
  CHECK(count == 1);
}

TEST_CASE("save() writes the document's own format whatever the extension", "[config][file]")
{
  const auto directory = test_helpers::temp_directory{"arude_config_file_io_format"};
  const auto path = directory.file("settings.toml");
  auto file = arude::config::document{arude::config::file_format::json};
  file.set("entry", file_io_test::entry{});

  file.save(path);

  CHECK(file_io_test::read_text(path) == file.to_string());
  CHECK(
    config_test::error_of([&] -> void { std::ignore = arude::config::document::load(path); }) ==
    arude::config::config_error::invalid_payload);
}

TEST_CASE("save() into a directory that does not exist is io_error and creates nothing", "[config][file]")
{
  const auto directory = test_helpers::temp_directory{"arude_config_file_io_no_dir"};
  const auto path = directory.path() / "missing" / "settings.toml";
  const auto file = arude::config::document{arude::config::file_format::toml};

  CHECK(config_test::error_of([&] -> void { file.save(path); }) == arude::config::config_error::io_error);
  CHECK_FALSE(std::filesystem::exists(directory.path() / "missing"));
}

TEST_CASE("the file errors name the caller's line, not the library's", "[config][file]")
{
  const auto directory = test_helpers::temp_directory{"arude_config_file_io_location"};

  try
  {
    std::ignore = arude::config::document::load(directory.file("missing.toml"));
    FAIL("load() did not throw");
  }
  catch(const arude::config::exception_t& error)
  {
    CHECK(std::string_view{error.where().file_name()}.contains("test_file_io.cpp"));
  }

  try
  {
    std::ignore = arude::config::document::format_of("settings.ini");
    FAIL("format_of() did not throw");
  }
  catch(const arude::config::exception_t& error)
  {
    CHECK(std::string_view{error.where().file_name()}.contains("test_file_io.cpp"));
  }

  try
  {
    arude::config::document{arude::config::file_format::toml}.save(directory.path() / "missing" / "a.toml");
    FAIL("save() did not throw");
  }
  catch(const arude::config::exception_t& error)
  {
    CHECK(std::string_view{error.where().file_name()}.contains("test_file_io.cpp"));
  }
}

TEST_CASE("load() of a directory is io_error, whatever missing says", "[config][file]")
{
  const auto directory = test_helpers::temp_directory{"arude_config_file_io_directory"};
  const auto path = directory.file("looks_like.toml");
  std::filesystem::create_directory(path);

  CHECK(
    config_test::error_of([&] -> void { std::ignore = arude::config::document::load(path); }) ==
    arude::config::config_error::io_error);
  CHECK(
    config_test::error_of(
      [&] -> void { std::ignore = arude::config::document::load(path, arude::config::if_missing::create); }) ==
    arude::config::config_error::io_error);
}

TEST_CASE("save() through a symbolic link writes the file it links to and keeps the link", "[config][file]")
{
  const auto directory = test_helpers::temp_directory{"arude_config_file_io_symlink"};
  const auto real = directory.file("real.toml");
  const auto link = directory.file("link.toml");
  test_helpers::write_text(real, "# In the real file.\n");
  auto error = std::error_code{};
  std::filesystem::create_symlink(real, link, error);
  if(error)
  {
    SKIP("cannot create a symbolic link here: " << error.message());
  }
  auto file = arude::config::document::load(link);

  file.set("entry", file_io_test::entry{.number = 5});
  file.save(link);

  CHECK(std::filesystem::is_symlink(link));
  CHECK(file_io_test::read_text(real).contains("# In the real file."));
  CHECK(arude::config::document::load(real).get<file_io_test::entry>("entry").number == 5);
  CHECK(arude::config::document::load(link).get<file_io_test::entry>("entry").number == 5);
}

TEST_CASE("save() through a link that leads nowhere is io_error", "[config][file]")
{
  const auto directory = test_helpers::temp_directory{"arude_config_file_io_dangling"};
  const auto link = directory.file("link.toml");
  auto error = std::error_code{};
  std::filesystem::create_symlink(directory.file("missing") / "real.toml", link, error);
  if(error)
  {
    SKIP("cannot create a symbolic link here: " << error.message());
  }

  CHECK(
    config_test::error_of([&] -> void { arude::config::document{arude::config::file_format::toml}.save(link); }) ==
    arude::config::config_error::io_error);
  CHECK(std::filesystem::is_symlink(link));
}

TEST_CASE("save() writes back to the file the document was loaded from", "[config][file]")
{
  const auto extension = GENERATE(std::string_view{".toml"}, std::string_view{".json"}, std::string_view{".xml"});
  const auto directory = test_helpers::temp_directory{"arude_config_file_io_save_back"};
  const auto path = directory.file(std::string{"settings"} + std::string{extension});

  auto created = arude::config::document::load(path, arude::config::if_missing::create);
  CHECK(created.path() == path);
  created.set("entry", file_io_test::entry{.number = 1, .text = "created"});
  created.save();

  auto loaded = arude::config::document::load(path);
  CHECK(loaded.path() == path);
  CHECK(loaded.get<file_io_test::entry>("entry").text == "created");
  loaded.set("entry", file_io_test::entry{.number = 2, .text = "loaded"});
  loaded.save();
  CHECK(arude::config::document::load(path).get<file_io_test::entry>("entry").text == "loaded");
}

TEST_CASE("save() refuses a document loaded from no file", "[config][file]")
{
  const auto made = arude::config::document{arude::config::file_format::toml};
  const auto parsed = arude::config::document::parse("", arude::config::file_format::toml);
  CHECK(made.path().empty());
  CHECK(parsed.path().empty());
  CHECK(config_test::error_of([&made] -> void { made.save(); }) == arude::config::config_error::io_error);
  CHECK(config_test::error_of([&parsed] -> void { parsed.save(); }) == arude::config::config_error::io_error);
}

TEST_CASE("save(path) writes a copy elsewhere and keeps the file the document came from", "[config][file]")
{
  const auto directory = test_helpers::temp_directory{"arude_config_file_io_save_as"};
  const auto original = directory.file("original.toml");
  const auto copy = directory.file("copy.toml");
  test_helpers::write_text(original, "[entry]\nversion = 1\nnumber = 1\ntext = \"original\"\n");

  auto file = arude::config::document::load(original);
  file.set("entry", file_io_test::entry{.number = 2, .text = "changed"});
  file.save(copy);
  CHECK(file.path() == original);
  CHECK(arude::config::document::load(original).get<file_io_test::entry>("entry").text == "original");
  CHECK(arude::config::document::load(copy).get<file_io_test::entry>("entry").text == "changed");
}

TEST_CASE("a copy saves to the same file; a moved-from document to none", "[config][file]")
{
  const auto directory = test_helpers::temp_directory{"arude_config_file_io_save_moved"};
  const auto path = directory.file("settings.toml");
  test_helpers::write_text(path, "[entry]\nversion = 1\nnumber = 1\ntext = \"kept\"\n");

  auto file = arude::config::document::load(path);
  const auto copy = file;
  CHECK(copy.path() == path);

  auto moved = std::move(file);
  CHECK(moved.path() == path);
  // The moved-from document is empty: were it to keep the path, its save()
  // would overwrite the file with nothing.
  // NOLINTNEXTLINE(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
  CHECK(file.path().empty());
  CHECK(config_test::error_of([&file] -> void { file.save(); }) == arude::config::config_error::io_error);

  auto assigned = arude::config::document{arude::config::file_format::toml};
  assigned = std::move(moved);
  CHECK(assigned.path() == path);
  // NOLINTNEXTLINE(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
  CHECK(moved.path().empty());
  CHECK(arude::config::document::load(path).get<file_io_test::entry>("entry").text == "kept");
}
