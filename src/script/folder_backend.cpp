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
#include "arude/script/vfs.hpp"
#include "arude/script/vfs_backend.hpp"

#include <algorithm>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <iterator>
#include <ranges>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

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
  const auto resolved = resolve(relative);
  if(!resolved || !std::filesystem::is_regular_file(resolved->second))
  {
    return std::unexpected{script_error::not_found};
  }
  auto file = std::ifstream{resolved->first, std::ios::binary};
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

///
///
auto folder_backend::do_list(const std::string_view relative) const
  -> std::expected<std::vector<vfs_entry>, script_error>
{
  const auto resolved = resolve(relative);
  if(!resolved || !std::filesystem::is_directory(resolved->second))
  {
    return std::unexpected{script_error::not_found};
  }
  auto error = std::error_code{};
  auto entries = std::vector<vfs_entry>{};
  for(auto iterator = std::filesystem::directory_iterator{resolved->first, error};
      !error && iterator != std::filesystem::directory_iterator{};
      iterator.increment(error))
  {
    const auto status = iterator->symlink_status(error);
    const auto utf8 = iterator->path().filename().u8string();
    auto name = std::string{utf8.begin(), utf8.end()};
    // A link, or a name no virtual path can spell, could not be read anyway.
    if(error ||
       std::filesystem::is_symlink(status) ||
       !vfs::is_valid_path(std::format("x:/{}", name)) ||
       (!std::filesystem::is_directory(status) && !std::filesystem::is_regular_file(status)))
    {
      error.clear();
      continue;
    }
    entries.push_back(vfs_entry{.name = std::move(name), .directory = std::filesystem::is_directory(status)});
  }
  if(error)
  {
    return std::unexpected{script_error::io_error};
  }
  std::ranges::sort(entries, {}, &vfs_entry::name);
  return entries;
}

///
///
auto folder_backend::resolve(const std::string_view relative) const
  -> std::expected<std::pair<std::filesystem::path, std::filesystem::file_status>, script_error>
{
  // Part by part, so that a symbolic link anywhere below the root is caught.
  // Each part is converted from UTF-8 explicitly: on Windows a path made from
  // a plain string would be read in the ANSI code page.
  auto path = root_;
  auto error = std::error_code{};
  auto status = std::filesystem::status(path, error);
  if(error || !std::filesystem::exists(status))
  {
    return std::unexpected{script_error::not_found};
  }
  if(relative.empty())
  {
    return std::pair{std::move(path), status};
  }
  for(const auto part : relative | std::views::split('/'))
  {
    path /= std::u8string{part.begin(), part.end()};
    status = std::filesystem::symlink_status(path, error);
    if(error || std::filesystem::is_symlink(status) || !std::filesystem::exists(status))
    {
      return std::unexpected{script_error::not_found};
    }
  }
  return std::pair{std::move(path), status};
}

} // namespace arude::script
