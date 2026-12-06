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

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace arude::script
{

///
/// A writable backend held to a quota: the bytes in its files may not grow
/// past a limit. How each addon's data: and cache: mounts are kept from
/// filling a disk.
///
/// What the files hold is counted the first time it is written to or asked
/// for, by walking every folder, and kept up to date from then on. Something
/// other than this backend changing the files is not seen until the backend
/// is made again. Folders take no room. A write that would end past the quota
/// is refused whole; one that shrinks a file is allowed even past it, so an
/// addon over its quota can always make room.
///
/// It may be used from several threads at once; writes and removes through
/// it take turns.
///
class quota_backend final : public vfs_backend
{
public: // Structors
  ///
  /// Ctor. Does not touch the files.
  /// \param inner The backend whose files are counted; never null.
  /// \param quota How many bytes its files may hold.
  ///
  quota_backend(std::shared_ptr<const vfs_backend> inner, std::uint64_t quota);

public: // Accessors
  ///
  /// Returns the quota.
  /// \return How many bytes the files may hold.
  ///
  [[nodiscard]] auto quota() const -> std::uint64_t;

  ///
  /// Says how many bytes the files hold, counting them if that has not been
  /// done yet.
  /// \return The bytes; script_error::io_error if a folder could not be read.
  ///
  [[nodiscard]] auto used() const -> std::expected<std::uint64_t, script_error>;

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
  /// Counts what the files hold if that has not been done yet. Call it with
  /// the mutex held.
  /// \return The bytes, or script_error::io_error.
  ///
  [[nodiscard]] auto count_locked() const -> std::expected<std::uint64_t, script_error>;

  ///
  /// \param relative A path inside the mount.
  /// \return The size of the file there; 0 if there is none.
  ///
  [[nodiscard]] auto size_of(std::string_view relative) const -> std::uint64_t;

private: // Variables
  std::shared_ptr<const vfs_backend> inner_;
  std::uint64_t quota_ = 0;
  mutable std::mutex mutex_;
  mutable std::optional<std::uint64_t> used_;
};

} // namespace arude::script
