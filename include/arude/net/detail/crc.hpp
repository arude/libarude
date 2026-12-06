///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The two checksums com_prot puts on the wire: CRC-8/AUTOSAR over every frame
/// header, and CRC-32C over message bodies, with the latter incremental so a
/// body can be checked as its frames arrive.
///
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace arude::net::detail
{

///
/// Lookup table for CRC-8/AUTOSAR: polynomial 0x2F, not reflected.
///
inline constexpr auto crc8_autosar_table = [] -> std::array<std::uint8_t, 256>
{
  static constexpr auto polynomial = 0x2FU;
  auto table = std::array<std::uint8_t, 256>{};
  for(auto index = std::size_t{0}; index < table.size(); ++index)
  {
    // Unsigned rather than std::uint8_t, which would be promoted to int for
    // every operator. Bits shifted out above the eighth never reach the low
    // eight, so dropping them at the end gives the same CRC.
    auto crc = static_cast<unsigned>(index);
    for(auto bit = 0; bit < 8; ++bit)
    {
      crc = (crc & 0x80U) != 0 ? (crc << 1U) ^ polynomial : crc << 1U;
    }
    table.at(index) = static_cast<std::uint8_t>(crc);
  }
  return table;
}();

///
/// Lookup table for CRC-32C (Castagnoli): reflected polynomial 0x82F63B78.
///
inline constexpr auto crc32c_table = [] -> std::array<std::uint32_t, 256>
{
  static constexpr auto polynomial = std::uint32_t{0x82F63B78};
  auto table = std::array<std::uint32_t, 256>{};
  for(auto index = std::size_t{0}; index < table.size(); ++index)
  {
    auto crc = static_cast<std::uint32_t>(index);
    for(auto bit = 0; bit < 8; ++bit)
    {
      crc = (crc & 1U) != 0 ? (crc >> 1U) ^ polynomial : crc >> 1U;
    }
    table.at(index) = crc;
  }
  return table;
}();

///
/// Computes CRC-8/AUTOSAR: init 0xFF, xorout 0xFF, check value 0xDF.
/// \param data Bytes to check.
/// \return The CRC.
///
[[nodiscard]] constexpr auto crc8_autosar(const std::span<const std::byte> data) -> std::uint8_t
{
  auto crc = std::uint8_t{0xFF};
  for(const auto byte : data)
  {
    // An 8-bit index into a 256-entry table is in range by its type.
    crc = crc8_autosar_table[static_cast<std::uint8_t>(crc ^ static_cast<std::uint8_t>(byte))];
  }
  return static_cast<std::uint8_t>(crc ^ 0xFFU);
}

///
/// Computes CRC-32C incrementally: init and xorout 0xFFFFFFFF, check value 0xE3069283.
///
class crc32c final
{
public: // Methods
  ///
  /// Adds bytes to the checksum.
  /// \param data Bytes, in order after those already added.
  ///
  constexpr auto update(std::span<const std::byte> data) -> void;

  ///
  /// Returns the checksum of everything added so far.
  /// \return The CRC.
  ///
  [[nodiscard]] constexpr auto value() const -> std::uint32_t;

  ///
  /// Computes the checksum of one buffer.
  /// \param data Bytes to check.
  /// \return The CRC.
  ///
  [[nodiscard]] static constexpr auto of(std::span<const std::byte> data) -> std::uint32_t;

private: // Variables
  std::uint32_t state_ = 0xFFFFFFFF;
};

///
///
constexpr auto crc32c::update(const std::span<const std::byte> data) -> void
{
  // TODO: AR: Use the SSE4.2 and ARMv8 CRC instructions where present; a table runs at roughly 0.5 GB/s.
  for(const auto byte : data)
  {
    // Masked to 8 bits, so in range of the 256-entry table.
    state_ = crc32c_table[(state_ ^ static_cast<std::uint8_t>(byte)) & 0xFFU] ^ (state_ >> 8U);
  }
}

///
///
constexpr auto crc32c::value() const -> std::uint32_t
{
  return state_ ^ 0xFFFFFFFFU;
}

///
///
constexpr auto crc32c::of(const std::span<const std::byte> data) -> std::uint32_t
{
  auto crc = crc32c{};
  crc.update(data);
  return crc.value();
}

} // namespace arude::net::detail
