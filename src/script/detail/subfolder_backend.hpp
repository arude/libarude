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
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace arude::script::detail
{

///
/// The files below one folder of another backend, as a backend of their own:
/// how each addon's addon: mount sees only its own folder of the location it
/// was found in, whatever backend serves that location.
///
class subfolder_backend final : public vfs_backend
{
public: // Structors
  ///
  /// Ctor.
  /// \param parent The backend holding the folder; never null.
  /// \param folder The folder's path inside it, already checked.
  ///
  subfolder_backend(std::shared_ptr<const vfs_backend> parent, std::string folder);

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
  /// \param relative A path inside the folder; empty for the folder.
  /// \return The path inside the parent.
  ///
  [[nodiscard]] auto in_parent(std::string_view relative) const -> std::string;

private: // Variables
  std::shared_ptr<const vfs_backend> parent_;
  std::string folder_;
};

} // namespace arude::script::detail
