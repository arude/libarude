///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/script/script_error.hpp"

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace arude::script
{

///
/// One entry of a folder, as vfs_backend::list() gives it.
///
struct vfs_entry final
{
  std::string name;       ///< Its name, a single path part.
  bool directory = false; ///< Whether it is a folder rather than a file.

  ///
  /// Entries compare by name, then kind.
  ///
  auto operator==(const vfs_entry&) const -> bool = default;
};

///
/// What vfs_backend::info() says about a file or folder.
///
struct vfs_info final
{
  std::uint64_t size = 0;                         ///< In bytes; 0 for a folder.
  bool directory = false;                         ///< Whether it is a folder rather than a file.
  std::chrono::system_clock::time_point modified; ///< When it was last written.
};

///
/// How vfs_backend::write() treats a file that is there.
///
enum class write_mode : std::uint8_t
{
  replace, ///< Replaced as a whole, so a reader sees the old file or the new, never half of one.
  append   ///< Added to at the end.
};

///
/// Where the files behind one mount of an arude::script::vfs come from: a
/// folder, and later Qt resources or a zip package.
///
/// A backend is handed paths the vfs has already checked: relative, with "/"
/// between the parts, and free of "..", empty parts and anything a file system
/// could take differently on another platform. A backend deriving from this
/// implements do_read(), do_list() and do_info(), and do_is_writable(),
/// do_write() and do_remove() if it can be written, and do_native_path() if
/// its files are files on disk. Writing changes what the backend serves, not
/// the backend, so the writing members are const too.
///
class vfs_backend
{
public: // Structors / Operators
  ///
  /// Dtor. Public and virtual: a vfs owns its backends and destroys them
  /// through this base.
  ///
  virtual ~vfs_backend() = default;

  ///
  /// A backend stands for one source of files, so it is not copied.
  ///
  vfs_backend(const vfs_backend&) = delete;

  ///
  /// Nor moved: a vfs holds it by pointer.
  ///
  vfs_backend(vfs_backend&&) = delete;

  ///
  /// \see vfs_backend(const vfs_backend&)
  ///
  auto operator=(const vfs_backend&) -> vfs_backend& = delete;

  ///
  /// \see vfs_backend(vfs_backend&&)
  ///
  auto operator=(vfs_backend&&) -> vfs_backend& = delete;

public: // Methods
  ///
  /// Reads a whole file.
  /// \param relative The path inside the mount, already checked by the vfs.
  /// \return The file's bytes; script_error::not_found if there is no file a
  ///         script may read there, script_error::io_error if it could not be
  ///         read.
  ///
  [[nodiscard]] auto read(std::string_view relative) const -> std::expected<std::string, script_error>;

  ///
  /// Lists a folder.
  /// \param relative The folder's path inside the mount, already checked by
  ///        the vfs; empty for the mount's own top.
  /// \return Its entries, ordered by name, without any a script could not
  ///         reach, such as symbolic links; script_error::not_found if there
  ///         is no folder a script may list there, script_error::io_error if
  ///         it could not be read.
  ///
  [[nodiscard]] auto list(std::string_view relative) const -> std::expected<std::vector<vfs_entry>, script_error>;

  ///
  /// Says whether scripts may write to the mount. Bound functions that take a
  /// path to write to, declared with .path_param(), accept only paths on a
  /// mount that says yes.
  /// \return Whether it may be written.
  ///
  [[nodiscard]] auto is_writable() const -> bool;

  ///
  /// Says what is at a path.
  /// \param relative The path inside the mount, already checked by the vfs;
  ///        empty for the mount's own top.
  /// \return What is there; script_error::not_found if there is nothing a
  ///         script may reach, script_error::io_error if it could not be read.
  ///
  [[nodiscard]] auto info(std::string_view relative) const -> std::expected<vfs_info, script_error>;

  ///
  /// Writes a file, making the folders it is in.
  /// \param relative The path inside the mount, already checked by the vfs.
  /// \param data The bytes.
  /// \param mode Whether to replace the file or add to it.
  /// \return Nothing; script_error::read_only if the mount cannot be
  ///         written, script_error::invalid_path if a folder or a name
  ///         differing only in case is in the way, script_error::over_quota
  ///         if the mount has no room, script_error::io_error if it failed.
  ///
  [[nodiscard]] auto write(std::string_view relative, std::string_view data, write_mode mode) const
    -> std::expected<void, script_error>;

  ///
  /// Removes a file, or a folder that is empty.
  /// \param relative The path inside the mount, already checked by the vfs.
  /// \return Nothing; script_error::read_only if the mount cannot be
  ///         written, script_error::not_found if nothing is there,
  ///         script_error::invalid_path for a folder that is not empty,
  ///         script_error::io_error if it failed.
  ///
  [[nodiscard]] auto remove(std::string_view relative) const -> std::expected<void, script_error>;

  ///
  /// Says which file on disk a path is, for the host alone: a debugger shows
  /// it to the developer, and scripts never see it.
  /// \param relative The path inside the mount, already checked by the vfs.
  /// \return The file's path on disk; nothing if there is no file a script
  ///         may read there, or if the backend's files are not on disk.
  ///
  [[nodiscard]] auto native_path(std::string_view relative) const -> std::optional<std::filesystem::path>;

protected: // Structors
  ///
  /// Default ctor, for the deriving class. Declared because the deleted copy
  /// ctor suppresses the implicit one.
  ///
  vfs_backend() = default;

private: // Virtuals
  ///
  /// Reads a whole file; see read().
  /// \param relative The path inside the mount.
  /// \return The bytes, or why there are none.
  ///
  [[nodiscard]] virtual auto do_read(std::string_view relative) const -> std::expected<std::string, script_error> = 0;

  ///
  /// Lists a folder; see list().
  /// \param relative The folder's path inside the mount.
  /// \return The entries, or why there are none.
  ///
  [[nodiscard]] virtual auto do_list(std::string_view relative) const
    -> std::expected<std::vector<vfs_entry>, script_error> = 0;

  ///
  /// Says whether the mount may be written; see is_writable(). A backend is
  /// read-only unless it says otherwise.
  /// \return Whether it may be written.
  ///
  [[nodiscard]] virtual auto do_is_writable() const -> bool { return {}; }

  ///
  /// Says what is at a path; see info().
  /// \param relative The path inside the mount.
  /// \return What is there, or why nothing is.
  ///
  [[nodiscard]] virtual auto do_info(std::string_view relative) const -> std::expected<vfs_info, script_error> = 0;

  ///
  /// Writes a file; see write(). A backend that cannot be written refuses.
  /// \param relative The path inside the mount.
  /// \param data The bytes.
  /// \param mode Whether to replace the file or add to it.
  /// \return Nothing, or why not.
  ///
  [[nodiscard]] virtual auto do_write(std::string_view relative, std::string_view data, write_mode mode) const
    -> std::expected<void, script_error>;

  ///
  /// Removes a file or an empty folder; see remove(). A backend that cannot
  /// be written refuses.
  /// \param relative The path inside the mount.
  /// \return Nothing, or why not.
  ///
  [[nodiscard]] virtual auto do_remove(std::string_view relative) const -> std::expected<void, script_error>;

  ///
  /// Says which file on disk a path is; see native_path(). A backend's files
  /// are not on disk unless it says otherwise.
  /// \param relative The path inside the mount.
  /// \return The file's path on disk, or nothing.
  ///
  [[nodiscard]] virtual auto do_native_path([[maybe_unused]] std::string_view relative) const
    -> std::optional<std::filesystem::path>
  {
    return {};
  }
};

///
///
inline auto vfs_backend::read(const std::string_view relative) const -> std::expected<std::string, script_error>
{
  return do_read(relative);
}

///
///
inline auto vfs_backend::list(const std::string_view relative) const
  -> std::expected<std::vector<vfs_entry>, script_error>
{
  return do_list(relative);
}

///
///
inline auto vfs_backend::is_writable() const -> bool
{
  return do_is_writable();
}

///
///
inline auto vfs_backend::info(const std::string_view relative) const -> std::expected<vfs_info, script_error>
{
  return do_info(relative);
}

///
///
inline auto
vfs_backend::write(const std::string_view relative, const std::string_view data, const write_mode mode) const
  -> std::expected<void, script_error>
{
  return do_write(relative, data, mode);
}

///
///
inline auto vfs_backend::remove(const std::string_view relative) const -> std::expected<void, script_error>
{
  return do_remove(relative);
}

///
///
inline auto vfs_backend::native_path(const std::string_view relative) const -> std::optional<std::filesystem::path>
{
  return do_native_path(relative);
}

///
///
inline auto vfs_backend::do_write(
  [[maybe_unused]] const std::string_view relative,
  [[maybe_unused]] const std::string_view data,
  [[maybe_unused]] const write_mode mode) const -> std::expected<void, script_error>
{
  return std::unexpected{script_error::read_only};
}

///
///
inline auto vfs_backend::do_remove([[maybe_unused]] const std::string_view relative) const
  -> std::expected<void, script_error>
{
  return std::unexpected{script_error::read_only};
}

} // namespace arude::script
