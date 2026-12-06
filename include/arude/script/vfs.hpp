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
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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
  /// \param name A mount's name.
  /// \return Its backend, or null if there is no such mount.
  ///
  [[nodiscard]] auto backend(std::string_view name) const -> std::shared_ptr<const vfs_backend>;

  ///
  /// \return The names of the mounts, in order.
  ///
  [[nodiscard]] auto mount_names() const -> std::vector<std::string>;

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
  /// Lists a folder, as vfs_backend::list() does.
  /// \param path A virtual path; a mount's name with ":/" alone lists its
  ///        top.
  /// \param loc The caller, reported by an exception.
  /// \return The entries, by name, or why there are none.
  /// \throws exception_t script_error::invalid_path as read() does.
  ///
  [[nodiscard]] auto list(std::string_view path, std::source_location loc = std::source_location::current()) const
    -> std::expected<std::vector<vfs_entry>, script_error>;

  ///
  /// Says what is at a path, as vfs_backend::info() does.
  /// \param path A virtual path; a mount's name with ":/" alone is its top.
  /// \param loc The caller, reported by an exception.
  /// \return What is there, or why nothing is.
  /// \throws exception_t script_error::invalid_path as read() does.
  ///
  [[nodiscard]] auto info(std::string_view path, std::source_location loc = std::source_location::current()) const
    -> std::expected<vfs_info, script_error>;

  ///
  /// Writes a file, as vfs_backend::write() does.
  /// \param path A virtual path.
  /// \param data The bytes.
  /// \param mode Whether to replace the file or add to it.
  /// \param loc The caller, reported by an exception.
  /// \return Nothing, or why not; script_error::read_only on a mount that
  ///         cannot be written.
  /// \throws exception_t script_error::invalid_path as read() does.
  ///
  [[nodiscard]] auto write(
    std::string_view path,
    std::string_view data,
    write_mode mode = write_mode::replace,
    std::source_location loc = std::source_location::current()) const -> std::expected<void, script_error>;

  ///
  /// Removes a file or an empty folder, as vfs_backend::remove() does.
  /// \param path A virtual path.
  /// \param loc The caller, reported by an exception.
  /// \return Nothing, or why not.
  /// \throws exception_t script_error::invalid_path as read() does.
  ///
  [[nodiscard]] auto remove(std::string_view path, std::source_location loc = std::source_location::current()) const
    -> std::expected<void, script_error>;

  ///
  /// Says which file on disk a virtual path is, as
  /// vfs_backend::native_path() does: for the host alone, never for scripts.
  /// \param path A virtual path.
  /// \return The file's path on disk; nothing if the path breaks the rules,
  ///         names no mount, or names no file on disk.
  ///
  [[nodiscard]] auto native_path(std::string_view path) const -> std::optional<std::filesystem::path>;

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

private: // Methods
  ///
  /// Finds the mount a path is on.
  /// \param path A virtual path.
  /// \param top Whether the mount's top, its name with ":/" alone, will do.
  /// \param loc The caller, reported by an exception.
  /// \return The mount's backend, and the path inside it.
  /// \throws exception_t script_error::invalid_path if the path breaks the
  ///         rules or names no mount.
  ///
  [[nodiscard]] auto locate(std::string_view path, bool top, std::source_location loc) const
    -> std::pair<const vfs_backend&, std::string_view>;

private: // Variables
  std::map<std::string, std::shared_ptr<const vfs_backend>, std::less<>> mounts_;
};

} // namespace arude::script
