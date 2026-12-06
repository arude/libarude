///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::script::folder_backend, a mount served from a folder on disk, and
/// arude::script::folder_access, whether scripts may write to it.
///
#pragma once

#include "arude/script/script_error.hpp"
#include "arude/script/vfs_backend.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace arude::script
{

///
/// Whether scripts may write to a folder_backend.
///
enum class folder_access : std::uint8_t
{
  read_only, ///< Read and listed only.
  read_write ///< Written too: files replaced, added to and removed.
};

///
/// A mount served from a folder on disk.
///
/// A path that passes through a symbolic link anywhere below the folder is
/// treated as having no file, so a link cannot lead a script out of the folder.
/// The folder itself may be reached through links; it is the host's choice.
///
/// Written to, it refuses a name that differs only in case from one already
/// in its folder, comparing ASCII letters without regard to case, since the
/// two would be one file on Windows and macOS. A file is replaced by writing
/// a temporary file beside it and renaming it over the old one.
///
class folder_backend final : public vfs_backend
{
public: // Structors
  ///
  /// Ctor.
  /// \param root The folder. It need not exist yet; until it does, every read
  ///        finds no file, and the first write makes it.
  /// \param mode Whether scripts may write to it.
  ///
  explicit folder_backend(std::filesystem::path root, folder_access mode = folder_access::read_only);

public: // Accessors
  ///
  /// Returns the folder.
  /// \return The path given to the ctor.
  ///
  [[nodiscard]] auto root() const -> const std::filesystem::path&;

private: // Virtuals
  ///
  /// \copydoc vfs_backend::do_read
  ///
  [[nodiscard]] auto do_read(std::string_view relative) const -> std::expected<std::string, script_error> override;

  ///
  /// \copydoc vfs_backend::do_list
  ///
  [[nodiscard]] auto do_list(std::string_view relative) const
    -> std::expected<std::vector<vfs_entry>, script_error> override;

  ///
  /// \copydoc vfs_backend::do_is_writable
  ///
  [[nodiscard]] auto do_is_writable() const -> bool override;

  ///
  /// \copydoc vfs_backend::do_info
  ///
  [[nodiscard]] auto do_info(std::string_view relative) const -> std::expected<vfs_info, script_error> override;

  ///
  /// \copydoc vfs_backend::do_write
  ///
  [[nodiscard]] auto do_write(std::string_view relative, std::string_view data, write_mode mode) const
    -> std::expected<void, script_error> override;

  ///
  /// \copydoc vfs_backend::do_remove
  ///
  [[nodiscard]] auto do_remove(std::string_view relative) const -> std::expected<void, script_error> override;

  ///
  /// \copydoc vfs_backend::do_native_path
  ///
  [[nodiscard]] auto do_native_path(std::string_view relative) const -> std::optional<std::filesystem::path> override;

private: // Methods
  ///
  /// Walks a path part by part, refusing any that is a symbolic link.
  /// \param relative The path inside the folder; empty for the folder.
  /// \return The path on disk and its status, or not_found.
  ///
  [[nodiscard]] auto resolve(std::string_view relative) const
    -> std::expected<std::pair<std::filesystem::path, std::filesystem::file_status>, script_error>;

  ///
  /// Makes the folders a file is to be written in, part by part, refusing
  /// links, files in the way, and names differing only in case from one
  /// there; and checks the file's own name the same way.
  /// \param relative The file's path inside the folder.
  /// \return The file's path on disk, or why it cannot be written.
  ///
  [[nodiscard]] auto prepare(std::string_view relative) const -> std::expected<std::filesystem::path, script_error>;

private: // Variables
  std::filesystem::path root_;
  folder_access mode_ = folder_access::read_only;
};

} // namespace arude::script
