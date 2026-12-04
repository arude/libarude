///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// A document kept in bytes rather than a file, and the connector pattern for
/// storage that is not a file: an EEPROM, a network, a buffer. The connector
/// reads the storage once, the document is the cache in between, and the
/// storage is written explicitly, and only when the bytes changed.
///

#include "arude/config/document.hpp"
#include "test/configuration/helpers/config_test.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace in_memory_test
{
namespace
{

using arude::config::document;
using arude::config::file_format;
using arude::config::part_mode;

///
/// A file written by hand in one format.
///
struct written
{
  file_format format = file_format::toml;
  std::string text;
};

///
/// What the device holds: one struct, so a single-part document.
///
struct settings
{
  static constexpr auto version = std::uint32_t{1};

  auto operator==(const settings&) const -> bool = default;

  double gain = 1.0;
  std::string label;
};

///
/// Stands in for an EEPROM, or any storage of bytes: reading and writing it
/// is slow, and writing wears it, so both are counted.
///
class device final
{
public:
  ///
  /// \return Everything stored.
  ///
  [[nodiscard]] auto read() -> std::vector<std::byte>;

  ///
  /// Replaces everything stored.
  ///
  auto write(std::span<const std::byte> bytes) -> void;

  ///
  /// \return How often read() was called.
  ///
  [[nodiscard]] auto reads() const -> int;

  ///
  /// \return How often write() was called.
  ///
  [[nodiscard]] auto writes() const -> int;

private:
  std::vector<std::byte> content_;
  int reads_ = 0;
  int writes_ = 0;
};

///
///
auto device::read() -> std::vector<std::byte>
{
  ++reads_;
  return content_;
}

///
///
auto device::write(const std::span<const std::byte> bytes) -> void
{
  ++writes_;
  content_.assign(bytes.begin(), bytes.end());
}

///
///
auto device::reads() const -> int
{
  return reads_;
}

///
///
auto device::writes() const -> int
{
  return writes_;
}

///
/// The connector's state: the document, and the bytes the device holds, to
/// tell whether the document has anything new for it.
///
struct cached
{
  std::vector<std::byte> stored;
  document file;
};

///
/// Reads the device, once.
///
auto load(device& storage, const file_format format) -> cached
{
  auto stored = storage.read();
  auto file = document::parse(stored, format, part_mode::single);
  return {.stored = std::move(stored), .file = std::move(file)};
}

///
/// Writes the document to the device if, and only if, its bytes changed.
/// \return Whether it wrote.
///
auto store(device& storage, cached& cache) -> bool
{
  auto bytes = cache.file.to_bytes();
  if(bytes == cache.stored)
  {
    return false;
  }
  storage.write(bytes);
  cache.stored = std::move(bytes);
  return true;
}

} // namespace
} // namespace in_memory_test

TEST_CASE("a device is read once and written only when the document's bytes change", "[config][memory]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto storage = in_memory_test::device{};

  // An empty device is an empty document.
  auto cache = in_memory_test::load(storage, format);
  auto current = cache.file.get_or_default<in_memory_test::settings>();
  CHECK(current == in_memory_test::settings{});

  // Changes go to the document; the device is written when the program says.
  current.gain = 2.5;
  current.label = "probe";
  cache.file.set(current);
  CHECK(in_memory_test::store(storage, cache));

  // Setting what is already there changes no byte, so nothing is written.
  cache.file.set(current);
  CHECK_FALSE(in_memory_test::store(storage, cache));

  current.gain = 3.0;
  cache.file.set(current);
  CHECK(in_memory_test::store(storage, cache));

  CHECK(storage.reads() == 1);
  CHECK(storage.writes() == 2);

  // What another program reads from the device later.
  const auto reread = in_memory_test::load(storage, format);
  CHECK(reread.file.get<in_memory_test::settings>() == current);
}

TEST_CASE("parse(bytes) and to_bytes() carry the text parse(text) and to_string() do", "[config][memory]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = in_memory_test::document{format};
  file.set("settings", in_memory_test::settings{.gain = 0.5, .label = "ü, UTF-8"});

  const auto text = file.to_string();
  const auto bytes = file.to_bytes();
  CHECK(bytes.size() == text.size());
  CHECK(std::ranges::equal(std::as_bytes(std::span{text}), bytes));

  const auto parsed = in_memory_test::document::parse(bytes, format);
  CHECK(parsed.to_string() == text);
  CHECK(parsed.get<in_memory_test::settings>("settings") == file.get<in_memory_test::settings>("settings"));
}

TEST_CASE("rewriting a part with the value it holds leaves the bytes unchanged", "[config][memory]")
{
  // Written by hand, with comments and spacing the library would not choose.
  // The first set() may reformat; a second with the same value must not.
  const auto [format, text] = GENERATE(
    in_memory_test::written{
      .format = arude::config::file_format::toml,
      .text = "# Settings.\n[settings]\nversion=1\ngain   = 2.0 # Calibrated.\nlabel = 'probe'\n"},
    in_memory_test::written{
      .format = arude::config::file_format::json,
      .text = "{ // Settings.\n\"settings\": {\"version\": 1, \"gain\": 2.0, \"label\": \"probe\"}}"},
    in_memory_test::written{
      .format = arude::config::file_format::xml,
      .text = "<config><!-- Settings. --><settings><version>1</version><gain>2.0</gain>"
              "<label>probe</label></settings></config>"});
  INFO(config_test::name_of(format));
  auto file = in_memory_test::document::parse(text, format);
  const auto value = file.get<in_memory_test::settings>("settings");

  file.set("settings", value);
  const auto first = file.to_bytes();
  file.set("settings", value);
  CHECK(file.to_bytes() == first);
}
