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
#include <functional>
#include <map>
#include <memory>
#include <source_location>
#include <string>
#include <string_view>

namespace arude::script
{

///
/// What a path is used for, which decides the mounts it may name.
///
enum class access : std::uint8_t
{
  read, ///< Read: any mount.
  write ///< Written: only a mount whose backend can be written.
};

///
/// The files scripts can reach, behind virtual paths.
///
/// Scripts never see a real path. Every path starts with the name of a mount,
/// "addon:/icons/play.svg", and each mount is served by a backend: a folder,
/// and later Qt resources or a zip package. A script therefore cannot even
/// name a file outside the mounts, and a path means the same on every
/// platform.
///
/// The rules for a path, so that one that is valid anywhere is valid
/// everywhere:
///
/// - It is a mount name, ":/", and a relative path. A mount name is lower case
///   letters, digits and "_", starting with a letter.
/// - Parts are separated by "/" only, and none is empty, "." or "..".
/// - No part holds a backslash, a control character or any of `<>:"|?*`, ends in
///   a dot or a space, or is a name Windows reserves (CON, PRN, AUX, NUL,
///   COM1-COM9, LPT1-LPT9), with or without an extension.
///
/// \code{.cpp}
/// auto files = arude::script::vfs{};
/// files.mount("addon", std::make_unique<arude::script::folder_backend>("addons/hello"));
/// auto text = files.read("addon:/defaults.toml"); // std::expected<std::string, script_error>
/// \endcode
///
/// Not thread-safe; it belongs to the thread that runs the scripts.
///
class vfs final
{
public: // Methods
  ///
  /// Adds a mount.
  /// \param name The mount's name: lower case letters, digits and "_",
  ///        starting with a letter.
  /// \param backend Where its files come from; never null. Shared, so one
  ///        backend can serve several mounts, or views into it.
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t script_error::invalid_path if the name is not one a
  ///         mount can have, or is taken.
  ///
  auto mount(
    std::string name,
    std::shared_ptr<const vfs_backend> backend,
    std::source_location loc = std::source_location::current()) -> void;

  ///
  /// Removes a mount, if there is one by that name.
  /// \param name The mount's name.
  /// \return Whether there was one.
  ///
  auto unmount(std::string_view name) -> bool;

  ///
  /// Says whether a mount exists.
  /// \param name The mount's name.
  /// \return Whether there is one by that name.
  ///
  [[nodiscard]] auto is_mounted(std::string_view name) const -> bool;

  ///
  /// Says whether a path may be used as asked: whether it keeps the rules,
  /// names a mount, and, to be written, a mount whose backend can be written.
  /// Whether a file is there is not looked at.
  /// \param path A virtual path.
  /// \param mode What it is used for.
  /// \return Whether it may be.
  ///
  [[nodiscard]] auto allows(std::string_view path, access mode) const -> bool;

  ///
  /// Reads a whole file.
  /// \param path A virtual path.
  /// \param loc The caller, reported by an exception.
  /// \return The file's bytes; script_error::not_found if there is no file a
  ///         script may read there, script_error::io_error if it could not be
  ///         read.
  /// \throws exception_t script_error::invalid_path if the path breaks the
  ///         rules or names no mount: a mistake in the caller, not a missing
  ///         file.
  ///
  [[nodiscard]] auto read(std::string_view path, std::source_location loc = std::source_location::current()) const
    -> std::expected<std::string, script_error>;

  ///
  /// Says whether a virtual path keeps the rules, whatever is mounted.
  /// \param path The path.
  /// \return Whether it does.
  ///
  [[nodiscard]] static auto is_valid_path(std::string_view path) -> bool;

  ///
  /// Says whether a name is one a mount can have.
  /// \param name The name.
  /// \return Whether it is.
  ///
  [[nodiscard]] static auto is_valid_mount_name(std::string_view name) -> bool;

private: // Variables
  std::map<std::string, std::shared_ptr<const vfs_backend>, std::less<>> mounts_;
};

} // namespace arude::script
