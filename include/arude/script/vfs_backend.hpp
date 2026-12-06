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

#include <expected>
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
/// Where the files behind one mount of an arude::script::vfs come from: a
/// folder, and later Qt resources or a zip package.
///
/// A backend is handed paths the vfs has already checked: relative, with "/"
/// between the parts, and free of "..", empty parts and anything a file system
/// could take differently on another platform. A backend deriving from this
/// implements do_read(), and do_is_writable() if it can be written.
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
};

///
///
inline auto vfs_backend::read(const std::string_view relative) const -> std::expected<std::string, script_error>
{
  return do_read(relative);
}

///
///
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

} // namespace arude::script
