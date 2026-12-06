///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::fs::detail::read_directory() and read_entry() for Windows. A
/// directory is listed with GetFileInformationByHandleEx(), whose
/// FileIdBothDirectoryInfo class carries each entry's file ID along with its
/// size and times, so nothing has to be opened per entry.
/// read_directory_posix.cpp has the other half.
///

#if (defined _WIN32)

  #include "arude/fs/detail/read_directory.hpp"
  #include "arude/fs/entry.hpp"

  // Keeps <windows.h> from defining min and max as macros, and from bringing
  // in the parts of the API that are not used here.
  #define NOMINMAX
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>

  #include <chrono>
  #include <cstddef>
  #include <cstdint>
  #include <filesystem>
  #include <memory>
  #include <string_view>
  #include <system_error>
  #include <type_traits>
  #include <vector>

namespace arude::fs::detail
{

namespace
{

///
/// Closes a handle.
///
struct handle_closer final
{
  ///
  /// Closes it.
  /// \param handle The handle.
  ///
  auto operator()(HANDLE handle) const noexcept -> void;
};

///
///
auto handle_closer::operator()(HANDLE handle) const noexcept -> void
{
  ::CloseHandle(handle);
}

///
/// The error the last failed call left.
/// \return It, as an error code.
///
auto last_error() -> std::error_code
{
  return {static_cast<int>(::GetLastError()), std::system_category()};
}

///
/// A FILETIME, as std::filesystem reports times.
/// \param time The time, in 100 ns ticks since 1601.
/// \return The same instant.
///
auto to_file_time(const LARGE_INTEGER time) -> std::filesystem::file_time_type
{
  #if (defined _MSVC_STL_VERSION)
  // Microsoft's library counts its file clock as FILETIME does, in 100 ns
  // ticks since 1601, and gives it from_utc() where others give from_sys(),
  // which the standard allows. The ticks are taken over as they are.
  return std::filesystem::file_time_type{std::filesystem::file_time_type::duration{time.QuadPart}};
  #else
  // The ticks between 1601, where FILETIME starts, and 1970, where
  // std::chrono::system_clock does.
  static constexpr auto ticks_to_unix_epoch = std::int64_t{116'444'736'000'000'000};
  using ticks_t = std::chrono::duration<std::int64_t, std::ratio<1, 10'000'000>>;

  const auto since_epoch = std::chrono::sys_time<ticks_t>{ticks_t{time.QuadPart - ticks_to_unix_epoch}};
  return std::chrono::time_point_cast<std::filesystem::file_time_type::duration>(
    std::chrono::file_clock::from_sys(since_epoch));
  #endif // #if (defined _MSVC_STL_VERSION)
}

///
/// The type of an entry with the given attributes.
/// \param attributes Its attributes.
/// \return Its type.
///
auto to_type(const DWORD attributes) -> entry_type
{
  if((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
  {
    // A symbolic link, a junction or another reparse point: never followed,
    // as a symbolic link is not on POSIX.
    return entry_type::symlink;
  }
  if((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
  {
    return entry_type::directory;
  }
  return entry_type::file;
}

///
/// Two 32-bit halves, as one 64-bit value.
/// \param high The upper half.
/// \param low The lower half.
/// \return The value.
///
auto join(const DWORD high, const DWORD low) -> std::uint64_t
{
  return (static_cast<std::uint64_t>(high) << 32U) | static_cast<std::uint64_t>(low);
}

///
/// What the listing says about an entry, as a scan records it.
///
/// A directory's time is left at zero. NTFS writes it into the parent's
/// listing lazily, as when the directory's own handle is next closed, which
/// a scan's reading the directory does, so the next scan would see it change
/// with nothing changed. A directory's size is zero everywhere already.
///
/// \param info The entry in the listing.
/// \param volume The serial number of the directory's volume.
/// \return The entry.
///
auto to_entry(const FILE_ID_BOTH_DIR_INFO& info, const std::uint64_t volume) -> entry
{
  const auto type = to_type(info.FileAttributes);
  return {
    .type = type,
    .size = type == entry_type::directory ? std::uint64_t{0}
          : static_cast<std::uint64_t>(info.EndOfFile.QuadPart),
    .modified = type == entry_type::directory ? std::filesystem::file_time_type{}
          : to_file_time(info.LastWriteTime),
    .id = {.device = volume, .index = static_cast<std::uint64_t>(info.FileId.QuadPart)},
  };
}

///
/// What a handle's information says about its entry, as a scan records it.
/// \param info The information.
/// \return The entry.
///
auto to_entry(const BY_HANDLE_FILE_INFORMATION& info) -> entry
{
  const auto type = to_type(info.dwFileAttributes);
  auto modified = LARGE_INTEGER{};
  modified.QuadPart =
    static_cast<LONGLONG>(join(info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime));
  return {
    .type = type,
    .size = type == entry_type::directory ? std::uint64_t{0}
          : join(info.nFileSizeHigh, info.nFileSizeLow),
    .modified = type == entry_type::directory ? std::filesystem::file_time_type{}
          : to_file_time(modified),
    .id =
      {.device = static_cast<std::uint64_t>(info.dwVolumeSerialNumber),
                                                          .index = join(info.nFileIndexHigh, info.nFileIndexLow)},
  };
}

} // namespace

///
///
auto read_directory(const std::filesystem::path& directory, std::error_code& error) -> std::vector<directory_item>
{
  error.clear();

  // FILE_FLAG_BACKUP_SEMANTICS is what lets CreateFileW open a directory at
  // all. Every sharing mode, so that the scan never stands in the way of
  // whatever is changing the tree.
  auto* const opened = ::CreateFileW(
    directory.c_str(),
    FILE_LIST_DIRECTORY,
    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
    nullptr,
    OPEN_EXISTING,
    FILE_FLAG_BACKUP_SEMANTICS,
    nullptr);
  if(opened == INVALID_HANDLE_VALUE)
  {
    error = last_error();
    return {};
  }
  const auto handle = std::unique_ptr<std::remove_pointer_t<HANDLE>, handle_closer>{opened};

  auto directory_info = BY_HANDLE_FILE_INFORMATION{};
  if(::GetFileInformationByHandle(handle.get(), &directory_info) == 0)
  {
    error = last_error();
    return {};
  }
  const auto volume = static_cast<std::uint64_t>(directory_info.dwVolumeSerialNumber);

  // The records are variable in length and 8-byte aligned, which a buffer of
  // 64-bit words guarantees for the first.
  static constexpr auto buffer_bytes = std::size_t{64 * 1024};
  auto buffer = std::vector<std::uint64_t>(buffer_bytes / sizeof(std::uint64_t));

  auto items = std::vector<directory_item>{};
  auto info_class = FileIdBothDirectoryRestartInfo;
  while(true)
  {
    if(::GetFileInformationByHandleEx(
         handle.get(), info_class, buffer.data(), static_cast<DWORD>(buffer.size() * sizeof(std::uint64_t))) == 0)
    {
      if(::GetLastError() != ERROR_NO_MORE_FILES)
      {
        error = last_error();
      }
      break;
    }
    info_class = FileIdBothDirectoryInfo;

    // The system wrote FILE_ID_BOTH_DIR_INFO records into the buffer, each
    // at the offset the one before gives, so reading them through a pointer
    // of that type reads objects of that type.
    const auto* record = reinterpret_cast<const std::byte*>(buffer.data());
    while(true)
    {
      const auto& info = *reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(record);
      const auto name =
        std::wstring_view{static_cast<const wchar_t*>(info.FileName), info.FileNameLength / sizeof(wchar_t)};
      if(name != L"." && name != L"..")
      {
        items.push_back({.name = std::filesystem::path{name}, .state = to_entry(info, volume)});
      }

      if(info.NextEntryOffset == 0)
      {
        break;
      }
      record += info.NextEntryOffset;
    }
  }
  return items;
}

///
///
auto read_entry(const std::filesystem::path& path, std::error_code& error) -> entry
{
  error.clear();

  // FILE_FLAG_OPEN_REPARSE_POINT opens a link itself rather than its target.
  auto* const opened = ::CreateFileW(
    path.c_str(),
    FILE_READ_ATTRIBUTES,
    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
    nullptr,
    OPEN_EXISTING,
    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
    nullptr);
  if(opened == INVALID_HANDLE_VALUE)
  {
    error = last_error();
    return {};
  }
  const auto handle = std::unique_ptr<std::remove_pointer_t<HANDLE>, handle_closer>{opened};

  auto info = BY_HANDLE_FILE_INFORMATION{};
  if(::GetFileInformationByHandle(handle.get(), &info) == 0)
  {
    error = last_error();
    return {};
  }
  return to_entry(info);
}

} // namespace arude::fs::detail

#endif // #if (defined _WIN32)
