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
#include "arude/script/vfs_backend.hpp"

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace arude::script
{

///
/// A mount served from a folder on disk.
///
/// A path that passes through a symbolic link anywhere below the folder is
/// treated as having no file, so a link cannot lead a script out of the folder.
/// The folder itself may be reached through links; it is the host's choice.
///
class folder_backend final : public vfs_backend
{
public: // Structors
  ///
  /// Ctor.
  /// \param root The folder. It need not exist yet; until it does, every read
  ///        finds no file.
  ///
  explicit folder_backend(std::filesystem::path root);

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

private: // Methods
  ///
  /// Walks a path part by part, refusing any that is a symbolic link.
  /// \param relative The path inside the folder; empty for the folder.
  /// \return The path on disk and its status, or not_found.
  ///
  [[nodiscard]] auto resolve(std::string_view relative) const
    -> std::expected<std::pair<std::filesystem::path, std::filesystem::file_status>, script_error>;

private: // Variables
  std::filesystem::path root_;
};

} // namespace arude::script
