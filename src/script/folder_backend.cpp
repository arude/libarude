///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "arude/script/folder_backend.hpp"

#include "arude/script/script_error.hpp"

#include <expected>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <ranges>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace arude::script
{

///
///
folder_backend::folder_backend(std::filesystem::path root)
  : root_{std::move(root)}
{
}

///
///
auto folder_backend::root() const -> const std::filesystem::path&
{
  return root_;
}

///
///
auto folder_backend::do_read(const std::string_view relative) const -> std::expected<std::string, script_error>
{
  // Part by part, so that a symbolic link anywhere below the root is caught.
  // Each part is converted from UTF-8 explicitly: on Windows a path made from
  // a plain string would be read in the ANSI code page.
  auto path = root_;
  auto status = std::filesystem::file_status{};
  for(const auto part : relative | std::views::split('/'))
  {
    path /= std::u8string{part.begin(), part.end()};
    auto error = std::error_code{};
    status = std::filesystem::symlink_status(path, error);
    if(error || std::filesystem::is_symlink(status) || !std::filesystem::exists(status))
    {
      return std::unexpected{script_error::not_found};
    }
  }
  if(!std::filesystem::is_regular_file(status))
  {
    return std::unexpected{script_error::not_found};
  }
  auto file = std::ifstream{path, std::ios::binary};
  if(!file)
  {
    return std::unexpected{script_error::io_error};
  }
  auto content = std::string{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
  if(file.bad())
  {
    return std::unexpected{script_error::io_error};
  }
  return content;
}

} // namespace arude::script
