///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "test/helpers/temp_directory.hpp"

#include "arude/exception.hpp"

#include <cstdint>
#include <filesystem>
#include <format>
#include <random>
#include <source_location>
#include <string>
#include <string_view>
#include <system_error>

namespace test_helpers
{
namespace
{

// A clash needs two runs to draw the same 64 bits, so a retry is already
// unheard of; running out of them means something other than chance, such as
// a temporary directory that reports every name as taken.
inline constexpr auto max_attempts = 16;

// Sixteen hex digits from two draws, since std::random_device hands out 32
// bits at a time. A PID would not do: it is shared by the threads of one run,
// and reused by the runs that follow.
auto random_suffix(std::random_device& device) -> std::string
{
  static constexpr auto half_width = 32U;
  const auto high = std::uint64_t{device()};
  const auto low = std::uint64_t{device()};
  return std::format("{:016x}", (high << half_width) | low);
}

// Creates the directory rather than checking for it first, so another run
// cannot take the name between the check and the creation; create_directory()
// says whether the directory is new, and an old one is never used.
auto create_unique_directory(const std::string_view name, const std::source_location location) -> std::filesystem::path
{
  const auto root = std::filesystem::temp_directory_path();
  auto device = std::random_device{};

  for(auto attempt = 0; attempt < max_attempts; ++attempt)
  {
    auto path = root / std::format("{}_{}", name, random_suffix(device));

    if(std::filesystem::create_directory(path))
    {
      return path;
    }
  }

  throw arude::exception<void>{
    std::format("test_helpers::temp_directory: no free name for '{}' in {}.", name, root.string()), location};
}

} // namespace

///
///
temp_directory::temp_directory(const std::string_view name, const std::source_location location)
  : path_{create_unique_directory(name, location)}
{
}

///
///
temp_directory::~temp_directory()
{
  // A destructor throws nothing, and a leftover directory under the temporary
  // directory is not worth reporting.
  auto error = std::error_code{};
  std::filesystem::remove_all(path_, error);
}

///
///
auto temp_directory::path() const -> const std::filesystem::path&
{
  return path_;
}

///
///
auto temp_directory::file(const std::string_view name) const -> std::filesystem::path
{
  return path_ / std::string{name};
}

} // namespace test_helpers
