///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::fs::detail::read_directory() and read_entry() for POSIX: readdir()
/// for the names and fstatat() for the rest. read_directory_windows.cpp has
/// the other half.
///

#if !(defined _WIN32)

  #include "arude/fs/detail/read_directory.hpp"
  #include "arude/fs/entry.hpp"

  #include <dirent.h>
  #include <fcntl.h>
  #include <sys/stat.h>

  #include <cerrno>
  #include <chrono>
  #include <cstdint>
  #include <ctime>
  #include <filesystem>
  #include <memory>
  #include <string_view>
  #include <system_error>
  #include <vector>

namespace arude::fs::detail
{

namespace
{

///
/// Closes a directory stream.
///
struct dir_closer final
{
  ///
  /// Closes it.
  /// \param dir The stream.
  ///
  auto operator()(DIR* dir) const noexcept -> void;
};

///
///
auto dir_closer::operator()(DIR* dir) const noexcept -> void
{
  ::closedir(dir);
}

///
/// A timestamp of stat(), as std::filesystem reports times.
/// \param time The timestamp.
/// \return The same instant.
///
auto to_file_time(const timespec& time) -> std::filesystem::file_time_type
{
  const auto since_epoch = std::chrono::sys_time<std::chrono::nanoseconds>{
    std::chrono::seconds{time.tv_sec} + std::chrono::nanoseconds{time.tv_nsec}};
  return std::chrono::time_point_cast<std::filesystem::file_time_type::duration>(
    std::chrono::file_clock::from_sys(since_epoch));
}

///
/// What stat() says about an entry, as a scan records it.
/// \param status What stat() returned.
/// \return The entry.
///
auto to_entry(const struct stat& status) -> entry
{
  auto type = entry_type::other;
  if(S_ISREG(status.st_mode))
  {
    type = entry_type::file;
  }
  else if(S_ISDIR(status.st_mode))
  {
    type = entry_type::directory;
  }
  else if(S_ISLNK(status.st_mode))
  {
    type = entry_type::symlink;
  }

  // The modification time's member has a different name on Apple's
  // platforms, which predate POSIX naming it.
  #if (defined __APPLE__)
  const auto& modified = status.st_mtimespec;
  #else
  const auto& modified = status.st_mtim;
  #endif // #if (defined __APPLE__)

  return {
    .type = type,
    .size = type == entry_type::directory ? std::uint64_t{0}
          : static_cast<std::uint64_t>(status.st_size),
    .modified = to_file_time(modified),
    .id = {.device = static_cast<std::uint64_t>(status.st_dev), .index = static_cast<std::uint64_t>(status.st_ino)},
  };
}

} // namespace

///
///
auto read_directory(const std::filesystem::path& directory, std::error_code& error) -> std::vector<directory_item>
{
  error.clear();

  const auto dir = std::unique_ptr<DIR, dir_closer>{::opendir(directory.c_str())};
  if(!dir)
  {
    error = std::error_code{errno, std::system_category()};
    return {};
  }
  const auto descriptor = ::dirfd(dir.get());

  auto items = std::vector<directory_item>{};
  while(true)
  {
    errno = 0;
    // NOLINTNEXTLINE(concurrency-mt-unsafe): safe on a stream no other thread uses, which this one is.
    const auto* const item = ::readdir(dir.get());
    if(item == nullptr)
    {
      if(errno != 0)
      {
        error = std::error_code{errno, std::system_category()};
      }
      break;
    }

    const auto name = std::string_view{static_cast<const char*>(item->d_name)};
    if(name == "." || name == "..")
    {
      continue;
    }

    struct stat status = {};
    if(::fstatat(descriptor, item->d_name, &status, AT_SYMLINK_NOFOLLOW) != 0)
    {
      // Gone since it was listed, or not examinable at all; either way there
      // is nothing to record.
      continue;
    }
    items.push_back({.name = std::filesystem::path{name}, .state = to_entry(status)});
  }
  return items;
}

///
///
auto read_entry(const std::filesystem::path& path, std::error_code& error) -> entry
{
  error.clear();
  struct stat status = {};
  if(::fstatat(AT_FDCWD, path.c_str(), &status, AT_SYMLINK_NOFOLLOW) != 0)
  {
    error = std::error_code{errno, std::system_category()};
    return {};
  }
  return to_entry(status);
}

} // namespace arude::fs::detail

#endif // #if !(defined _WIN32)
