///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The operating system's change notifications, as a watch uses them:
/// arude::fs::detail::notifier and what it reports,
/// arude::fs::detail::notification. inotify on Linux, in notifier_inotify.cpp;
/// FSEvents on macOS, in notifier_fsevents.cpp; ReadDirectoryChangesW on
/// Windows, in notifier_windows.cpp; nothing anywhere else, in
/// notifier_none.cpp.
///
#pragma once

#include "arude/fs/scan_root.hpp"
#include "arude/pimpl_owner.hpp"

#include <chrono>
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

namespace arude::fs::detail
{

///
/// What notifier::wait() returns.
///
struct notification final
{
  std::vector<std::filesystem::path> directories; ///< Directories whose entries changed, possibly repeated.
  bool overflow = false; ///< Whether notifications were lost, so that only a full scan can tell what changed.
};

///
/// Change notifications for the directories of a watch, and the clock the
/// watch's automatic scans run by: wait() returns when a directory changed,
/// when a deadline passes, or when woken, whichever comes first.
///
/// Where the platform offers no notifications, or they are turned off, or
/// they cannot be set up, it is inactive: wait() then only waits, and the
/// watch falls back to scanning at intervals.
///
/// inotify watches a directory by itself, not with what is beneath it, so a
/// watch adds every directory it reads, before reading it. A change made
/// between the two is then both seen by the read and notified, rather than
/// missed. FSEvents and ReadDirectoryChangesW watch each root's base with
/// everything beneath it from the start, excluded parts included, and ignore
/// what is added; the watch drops what they notify about excluded parts.
///
/// A notification names the directory a change was in, as the watch spells
/// paths: a root's base and the path relative to it, joined.
///
class notifier final : private pimpl_owner<notifier>
{
public:
  class impl_t; // Defined once per platform.

  ///
  /// Ctor, which starts watching each root's base where notifications cover
  /// a whole tree at once.
  /// \param enabled Whether to use notifications at all.
  /// \param roots What will be watched. Need not outlive the notifier.
  /// \throws std::system_error If what wake() needs cannot be set up.
  ///
  notifier(bool enabled, std::span<const scan_root> roots);

  ///
  /// Dtor, which stops every notification.
  ///
  ~notifier() noexcept;

  ///
  /// Owns the operating system's resources, so it is not copied.
  ///
  notifier(const notifier&) = delete;

  ///
  /// \see notifier(const notifier&)
  ///
  notifier(notifier&&) = delete;

  ///
  /// \see notifier(const notifier&)
  ///
  auto operator=(const notifier&) -> notifier& = delete;

  ///
  /// \see notifier(const notifier&)
  ///
  auto operator=(notifier&&) -> notifier& = delete;

  ///
  /// Whether notifications are received at all.
  /// \return False where the platform has none, where they were not enabled,
  ///         or where they could not be set up.
  ///
  [[nodiscard]] auto active() const -> bool;

  ///
  /// Whether every directory added since the last renew() is watched.
  /// \return False if inactive, or if adding one failed for any reason but
  ///         its being gone or unreadable.
  ///
  [[nodiscard]] auto complete() const -> bool;

  ///
  /// Watches a directory, or refreshes the path a watched one is known by.
  /// Safe to call from several threads at once. Does nothing while inactive.
  /// \param directory The directory.
  ///
  auto add(const std::filesystem::path& directory) -> void;

  ///
  /// Stops watching a directory, as when it has been moved out of the tree.
  /// Safe to call from several threads at once.
  /// \param directory The directory, by the path it was last added as.
  ///
  auto forget(const std::filesystem::path& directory) -> void;

  ///
  /// Forgets the failures complete() reports, as a full scan does, which
  /// adds every directory again.
  ///
  auto renew() -> void;

  ///
  /// Waits for notifications. Called from one thread at a time.
  /// \param deadline When to give up; never, if empty.
  /// \return What changed; nothing at the deadline, or once woken.
  ///
  [[nodiscard]] auto wait(std::optional<std::chrono::steady_clock::time_point> deadline) -> notification;

  ///
  /// Makes wait() return at once, now and from then on. Safe to call from any
  /// thread, during wait() or not.
  ///
  auto wake() -> void;
};

} // namespace arude::fs::detail
