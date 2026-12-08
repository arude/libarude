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
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <iterator>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace arude::script
{

namespace
{

///
/// \param lhs A name.
/// \param rhs Another.
/// \return Whether they are the same but for the case of ASCII letters.
///
auto same_ignoring_case(const std::string_view lhs, const std::string_view rhs) -> bool
{
  const auto lower = [](const char c) -> char { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
  return std::ranges::equal(lhs, rhs, [&lower](const char a, const char b) -> bool { return lower(a) == lower(b); });
}

///
/// \param folder A folder on disk.
/// \param name A name to be made in it.
/// \return Whether something else in it has the same name but for case.
///
auto collides(const std::filesystem::path& folder, const std::string_view name) -> bool
{
  auto error = std::error_code{};
  for(auto iterator = std::filesystem::directory_iterator{folder, error};
      !error && iterator != std::filesystem::directory_iterator{};
      iterator.increment(error))
  {
    const auto utf8 = iterator->path().filename().u8string();
    const auto other = std::string{utf8.begin(), utf8.end()};
    if(other != name && same_ignoring_case(other, name))
    {
      return true;
    }
  }
  return false;
}

///
/// \param part A part of a relative path, as UTF-8.
/// \return It as a path, converted explicitly: on Windows a path made from a
///         plain string would be read in the ANSI code page.
///
auto path_part(const std::string_view part) -> std::filesystem::path
{
  return std::filesystem::path{
    std::u8string{part.begin(), part.end()}
  };
}

///
/// Writes a file whole: to a temporary file beside it, renamed over it.
/// \param target The file.
/// \param data The bytes.
/// \return Nothing, or io_error.
///
auto replace_file(const std::filesystem::path& target, const std::string_view data) -> std::expected<void, script_error>
{
  auto temporary = target;
  temporary += ".arude-write";
  {
    auto file = std::ofstream{temporary, std::ios::binary | std::ios::trunc};
    file.write(data.data(), static_cast<std::streamsize>(data.size()));
    file.close();
    if(!file)
    {
      auto ignored = std::error_code{};
      std::filesystem::remove(temporary, ignored);
      return std::unexpected{script_error::io_error};
    }
  }
  auto error = std::error_code{};
  std::filesystem::rename(temporary, target, error);
  if(error)
  {
    auto ignored = std::error_code{};
    std::filesystem::remove(temporary, ignored);
    return std::unexpected{script_error::io_error};
  }
  return {};
}

} // namespace

///
///
folder_backend::folder_backend(std::filesystem::path root, const folder_access mode)
  : root_{std::move(root)}
  , mode_{mode}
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
auto folder_backend::do_is_writable() const -> bool
{
  return mode_ == folder_access::read_write;
}

///
///
auto folder_backend::do_info(const std::string_view relative) const -> std::expected<vfs_info, script_error>
{
  const auto resolved = resolve(relative);
  if(!resolved)
  {
    return std::unexpected{resolved.error()};
  }
  const auto& [path, status] = *resolved;
  const auto directory = std::filesystem::is_directory(status);
  if(!directory && !std::filesystem::is_regular_file(status))
  {
    return std::unexpected{script_error::not_found};
  }
  auto error = std::error_code{};
  const auto size = directory ? std::uintmax_t{0} : std::filesystem::file_size(path, error);
  const auto written = std::filesystem::last_write_time(path, error);
  if(error)
  {
    return std::unexpected{script_error::io_error};
  }
  // Moved across by the distance from now on each clock, since clock_cast
  // from the file clock is not in every standard library yet.
  const auto modified = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
    written - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
  return vfs_info{.size = static_cast<std::uint64_t>(size), .directory = directory, .modified = modified};
}

///
///
auto folder_backend::do_write(const std::string_view relative, const std::string_view data, const write_mode mode) const
  -> std::expected<void, script_error>
{
  if(mode_ != folder_access::read_write)
  {
    return std::unexpected{script_error::read_only};
  }
  const auto target = prepare(relative);
  if(!target)
  {
    return std::unexpected{target.error()};
  }
  if(mode == write_mode::replace)
  {
    return replace_file(*target, data);
  }
  auto file = std::ofstream{*target, std::ios::binary | std::ios::app};
  file.write(data.data(), static_cast<std::streamsize>(data.size()));
  file.close();
  if(!file)
  {
    return std::unexpected{script_error::io_error};
  }
  return {};
}

///
///
auto folder_backend::do_remove(const std::string_view relative) const -> std::expected<void, script_error>
{
  if(mode_ != folder_access::read_write)
  {
    return std::unexpected{script_error::read_only};
  }
  const auto resolved = resolve(relative);
  if(!resolved || relative.empty())
  {
    return std::unexpected{script_error::not_found};
  }
  auto error = std::error_code{};
  if(std::filesystem::is_directory(resolved->second) && !std::filesystem::is_empty(resolved->first, error))
  {
    return std::unexpected{script_error::invalid_path};
  }
  if(error || !std::filesystem::remove(resolved->first, error) || error)
  {
    return std::unexpected{script_error::io_error};
  }
  return {};
}

///
///
auto folder_backend::do_native_path(const std::string_view relative) const -> std::optional<std::filesystem::path>
{
  auto resolved = resolve(relative);
  if(!resolved)
  {
    return {};
  }
  return std::move(resolved->first);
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
    path /= path_part(std::string_view{part.begin(), part.end()});
    status = std::filesystem::symlink_status(path, error);
    if(error || std::filesystem::is_symlink(status) || !std::filesystem::exists(status))
    {
      return std::unexpected{script_error::not_found};
    }
  }
  return std::pair{std::move(path), status};
}

///
///
auto folder_backend::prepare(const std::string_view relative) const
  -> std::expected<std::filesystem::path, script_error>
{
  auto error = std::error_code{};
  std::filesystem::create_directories(root_, error);
  if(error || !std::filesystem::is_directory(root_))
  {
    return std::unexpected{script_error::io_error};
  }
  auto path = root_;
  auto parts = std::vector<std::string_view>{};
  for(const auto part : relative | std::views::split('/'))
  {
    parts.emplace_back(part.begin(), part.end());
  }
  for(auto index = std::size_t{0}; index < parts.size(); ++index)
  {
    const auto last = index + 1 == parts.size();
    auto next = path / path_part(parts[index]);
    const auto status = std::filesystem::symlink_status(next, error);
    if(error && status.type() != std::filesystem::file_type::not_found)
    {
      return std::unexpected{script_error::io_error};
    }
    error.clear();
    // Checked whether or not the part seems to be there: on a file system
    // that ignores case, a name differing only in case seems to be.
    if(collides(path, parts[index]))
    {
      return std::unexpected{script_error::invalid_path};
    }
    if(!std::filesystem::exists(status))
    {
      if(!last && (!std::filesystem::create_directory(next, error) || error))
      {
        return std::unexpected{script_error::io_error};
      }
    }
    else if(std::filesystem::is_symlink(status) ||
            (last ? !std::filesystem::is_regular_file(status) : !std::filesystem::is_directory(status)))
    {
      return std::unexpected{script_error::invalid_path};
    }
    path = std::move(next);
  }
  return path;
}

} // namespace arude::script
