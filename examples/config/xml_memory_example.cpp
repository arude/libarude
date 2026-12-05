///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// A single-part XML document kept on a device rather than in a file: one
/// struct, the calibration of a sensor, on something like an EEPROM.
///
/// arude::config never touches the device. A connector reads it once into
/// bytes, the document is the cache while the program works, and the
/// connector writes it back when the program says so, and only if a byte
/// changed. That is what keeps an EEPROM from being worn by writes that change
/// nothing:
///  1. The device holds a version 1 calibration, from an older firmware.
///  2. The program reads it, upgraded to version 2 on the way.
///  3. It adds what version 2 knows and stores: one write.
///  4. It sets the same value again and stores: no write.
///
#include "arude/config.hpp"
#include "arude/exception_report.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <format>
#include <print>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{

///
/// The calibration as the older firmware stored it.
///
struct calibration_v1
{
  static constexpr auto version = std::uint32_t{1};

  double gain = 1.0;
  double offset = 0.0;
};

///
/// The calibration now, with the serial number of the sensor it belongs to.
///
struct calibration_v2
{
  using previous_t = calibration_v1;

  static constexpr auto version = std::uint32_t{2};

  ///
  /// Converts what an older firmware stored; the serial number is not known yet.
  ///
  static auto upgrade(const calibration_v1& old) -> calibration_v2;

  double gain = 1.0;
  double offset = 0.0;
  std::string serial;
};

///
///
auto calibration_v2::upgrade(const calibration_v1& old) -> calibration_v2
{
  return {.gain = old.gain, .offset = old.offset, .serial = {}};
}

///
/// Stands in for an EEPROM: a fixed number of bytes, 0xFF where erased.
/// Reading and writing it are slow, and writing wears it, so both are counted.
///
class device final
{
public:
  ///
  /// The value of an erased byte.
  ///
  static constexpr auto erased = std::byte{0xFF};

  ///
  /// A device as something else left it.
  /// \param capacity How many bytes it holds.
  /// \param content What it holds from the start; the rest is erased.
  /// \throws std::length_error If content does not fit.
  ///
  device(std::size_t capacity, std::span<const std::byte> content);

  ///
  /// \return Every byte, the erased ones after the content included.
  ///
  [[nodiscard]] auto read() -> std::vector<std::byte>;

  ///
  /// \return Every byte, without counting a read: to show what it holds.
  ///
  [[nodiscard]] auto peek() const -> std::span<const std::byte>;

  ///
  /// Writes bytes from the start, and erases the rest.
  /// \throws std::length_error If they do not fit.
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
device::device(const std::size_t capacity, const std::span<const std::byte> content)
  : content_(capacity, erased)
{
  // Not through write(), which would count it.
  if(content.size() > capacity)
  {
    throw std::length_error{std::format("{} bytes do not fit a device of {}.", content.size(), capacity)};
  }
  std::ranges::copy(content, content_.begin());
}

///
///
auto device::read() -> std::vector<std::byte>
{
  ++reads_;
  return content_;
}

///
///
auto device::peek() const -> std::span<const std::byte>
{
  return content_;
}

///
///
auto device::write(const std::span<const std::byte> bytes) -> void
{
  if(bytes.size() > content_.size())
  {
    throw std::length_error{std::format("{} bytes do not fit a device of {}.", bytes.size(), content_.size())};
  }
  ++writes_;
  const auto end = std::ranges::copy(bytes, content_.begin()).out;
  std::fill(end, content_.end(), erased);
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
/// \return The content of an image read from the device: everything before
///         the first erased byte. 0xFF never occurs in UTF-8, so it cannot
///         be part of the XML.
///
auto content_of(const std::span<const std::byte> image) -> std::span<const std::byte>
{
  return image.first(static_cast<std::size_t>(std::ranges::find(image, device::erased) - image.begin()));
}

///
/// The connector's state between reading the device and writing it: what the
/// device holds, and the document made of it, in which the program works.
///
struct cached
{
  std::vector<std::byte> stored;
  arude::config::document file;
};

///
/// Reads the device, once.
/// \throws arude::config::exception_t If what it holds does not parse.
///
auto load(device& storage) -> cached
{
  auto stored = std::ranges::to<std::vector>(content_of(storage.read()));
  auto file = arude::config::document::parse(stored, arude::config::file_format::xml, arude::config::part_mode::single);
  return {.stored = std::move(stored), .file = std::move(file)};
}

///
/// Writes the document to the device if, and only if, a byte changed.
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

///
/// \return The content of the device, as text.
///
auto text_on(const device& storage) -> std::string
{
  const auto content = content_of(storage.peek());
  return std::ranges::to<std::string>(
    content | std::views::transform([](const std::byte b) -> char { return static_cast<char>(b); }));
}

///
/// What the older firmware left on the device.
///
inline constexpr auto older_firmware_xml = std::string_view{
  R"(<?xml version="1.0"?>
<!-- Calibration of the sensor on this board. -->
<config>
  <version>1</version>
  <!-- Measured at the factory. -->
  <gain>1.25</gain>
  <offset>-0.5</offset>
</config>
)"};

} // namespace

///
///
auto main() -> int
{
  try
  {
    // 1. The device as the older firmware left it.
    static constexpr auto capacity = std::size_t{512};
    auto storage = device{capacity, std::as_bytes(std::span{older_firmware_xml})};
    std::println("On the device before:\n{}", text_on(storage));

    // 2. Read once; version 1 on the device, read as version 2.
    auto cache = load(storage);
    auto calibration = cache.file.get<calibration_v2>();

    // 3. Change it in the document, then store it on the device.
    calibration.serial = "SN-0042";
    cache.file.set(calibration);
    std::println("Stored after adding the serial number: {}", store(storage, cache));

    // 4. Nothing new, so nothing to write.
    cache.file.set(calibration);
    std::println("Stored after setting the same value:   {}", store(storage, cache));

    std::println("Device reads: {}, writes: {}\n", storage.reads(), storage.writes());
    std::println("On the device after:\n{}", text_on(storage));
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
