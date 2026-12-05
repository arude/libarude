///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// One scan, full or partial, read a directory at a time:
/// arude::fs::detail::scan_pass, with its tasks arude::fs::detail::scan_task,
/// how each is read, arude::fs::detail::read_mode, what a partial one is
/// asked to read, arude::fs::detail::requests_t, and what one hands over,
/// arude::fs::detail::pass_result.
///
#pragma once

#include "arude/fs/entry.hpp"
#include "arude/fs/listing.hpp"
#include "arude/fs/scan_root.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <system_error>
#include <utility>
#include <vector>

namespace arude::fs::detail
{

// Only taken by pointer here; the full type is in arude/fs/detail/notifier.hpp.
class notifier;

} // namespace arude::fs::detail

namespace arude::fs::detail
{

///
/// How a directory is read.
///
enum class read_mode : std::uint8_t
{
  fresh,   ///< Not listed yet: read it and everything beneath it.
  shallow, ///< Listed: check it, read its entries, and read whatever is new beneath it.
  deep     ///< Listed: check it, and read it and everything beneath it again.
};

///
/// One directory to read.
///
struct scan_task final
{
  std::size_t visit = 0;             ///< Which of the pass's visits it belongs to.
  std::filesystem::path relative;    ///< The directory, relative to its root's base.
  read_mode mode = read_mode::fresh; ///< How to read it.
};

///
/// What a partial pass is asked to read: paths, each mapped to whether
/// everything beneath it is to be read again too.
///
using requests_t = std::map<std::filesystem::path, bool>;

///
/// What a pass hands over.
///
struct pass_result final
{
  bool full = false;              ///< Whether after is the whole listing, rather than the part a partial pass read.
  listing_t before;               ///< For a partial pass, what the part read held before; empty for a full one.
  listing_t after;                ///< What the part read holds now, or for a full pass, everything.
  std::vector<scan_error> errors; ///< The directories that could not be read.
};

///
/// One scan, read a directory at a time, from as many threads at once as the
/// caller likes.
///
/// It is the part of arude::fs::watch that needs no scheduler, kept out of the
/// template so it is compiled once: the watch reads each directory as a task
/// of its own, and scan() reads them one after another.
///
/// A full pass reads every root from scratch. A partial pass reads only the
/// directories it is asked to, which is what a watch does when notifications
/// say where something changed: each such directory is checked and its
/// entries read; what is new beneath it is read in full, and subdirectories
/// that were there before are left as the listing has them, since any change
/// within them is notified for them in turn. It hands over the part of the
/// listing it read, as it was and as it is, rather than the whole, so what
/// it costs is in proportion to what changed.
///
/// It also keeps the count of directories still to be read, which the watch
/// uses to tell when the last of its tasks has finished.
///
class scan_pass final
{
public:
  ///
  /// Ctor for a full pass.
  /// \param roots What to read. Must outlive the pass.
  /// \param previous The listing before this pass. Must outlive the pass, and
  ///        must not change while it runs.
  /// \param watcher Where to add each directory before it is read; nowhere if
  ///        null.
  ///
  scan_pass(std::span<const scan_root> roots, const listing_t& previous, notifier* watcher);

  ///
  /// Ctor for a partial pass.
  ///
  /// A path that is a listed directory, or a root's base, is read as asked.
  /// Anything else, a file or something not listed, has its nearest listed
  /// directory read instead, and only shallowly, which finds it if it is new.
  /// A path is left out if it lies in none of the roots, if it or a directory
  /// on the way to it is excluded, if it is neither listed nor there, or if it
  /// lies beneath another path read deeply. Where roots lie within one
  /// another, a path belongs to the innermost.
  ///
  /// \param roots What may be read. Must outlive the pass.
  /// \param previous The listing before this pass. Must outlive the pass, and
  ///        must not change while it runs.
  /// \param requests What to read.
  /// \param watcher Where to add each directory before it is read; nowhere if
  ///        null.
  ///
  scan_pass(std::span<const scan_root> roots, const listing_t& previous, const requests_t& requests, notifier* watcher);

  ///
  /// The directories to read first.
  /// \return One task for each root, or for each directory asked for.
  ///
  [[nodiscard]] auto tasks() const -> std::vector<scan_task>;

  ///
  /// Reads one directory and records what it holds. Safe to call from several
  /// threads at once, for different directories.
  ///
  /// A directory that cannot be read is recorded as an error, and what the
  /// previous listing had beneath it is kept rather than reported removed.
  /// One that is no longer there is not an error, unless it is a root's base.
  ///
  /// \param task The directory.
  /// \return The subdirectories still to be read.
  /// \throws std::bad_alloc If memory runs out, or whatever a filter throws.
  ///
  [[nodiscard]] auto read(const scan_task& task) -> std::vector<scan_task>;

  ///
  /// Reads a directory and everything still to be read beneath it, on the
  /// calling thread.
  /// \param task The directory.
  /// \throws What read() throws.
  ///
  auto read_tree(const scan_task& task) -> void;

  ///
  /// Records a directory as not read, so that what the previous listing had
  /// there is kept.
  /// \param task The directory.
  /// \param error Why.
  /// \throws std::bad_alloc If memory runs out.
  ///
  auto fail(const scan_task& task, std::error_code error) -> void;

  ///
  /// Counts one more directory still to be read. Call it before handing the
  /// directory to whatever will read it.
  ///
  auto add_pending() -> void;

  ///
  /// Counts one directory done.
  /// \return True for the last of them, after which the pass is complete.
  ///
  [[nodiscard]] auto finish_one() -> bool;

  ///
  /// Hands over what the pass recorded. Call it once, after the last
  /// directory, and nothing else afterwards.
  /// \return What it found.
  /// \throws std::bad_alloc If memory runs out.
  ///
  [[nodiscard]] auto finish() -> pass_result;

private:
  ///
  /// What became of a directory a pass started from.
  ///
  enum class outcome : std::uint8_t
  {
    pending,  ///< Not read yet, or never: left as it was.
    read,     ///< Read.
    gone,     ///< No longer there.
    replaced, ///< Something else is there now, read afresh if it is a directory.
    failed    ///< Could not be read: left as it was.
  };

  ///
  /// Where a partial pass reads for one path it was asked to.
  ///
  struct target_t final
  {
    std::filesystem::path directory; ///< The directory to read.
    std::size_t root = 0;            ///< Its root.
    bool deep = false;               ///< Whether everything beneath it is read again.
  };

  ///
  /// A directory a pass started from, and everything it found from there.
  ///
  struct visit_t final
  {
    std::size_t root = 0;                 ///< Its root.
    std::filesystem::path directory;      ///< The directory.
    std::filesystem::path relative;       ///< The directory, relative to its root's base.
    read_mode mode = read_mode::fresh;    ///< How it is read.
    outcome result = outcome::pending;    ///< What became of it.
    std::set<std::filesystem::path> kept; ///< Its subdirectories left as they were listed.
    listing_t found;                      ///< What it and everything read from it hold.
  };

  ///
  /// Where to read for a path a partial pass was asked to.
  /// \param requested The path.
  /// \param deep Whether everything beneath it is to be read again.
  /// \return The directory; nothing if the path is in none of the roots,
  ///         excluded, or neither listed nor there.
  ///
  [[nodiscard]] auto target_of(const std::filesystem::path& requested, bool deep) const -> std::optional<target_t>;

  ///
  /// Reads a directory new to the listing.
  /// \param task The directory.
  /// \return Its subdirectories.
  ///
  auto read_fresh(const scan_task& task) -> std::vector<scan_task>;

  ///
  /// Checks and reads a directory a partial pass was asked to.
  /// \param task The directory.
  /// \return Its subdirectories still to be read.
  ///
  auto read_listed(const scan_task& task) -> std::vector<scan_task>;

  ///
  /// Checks that a directory a partial pass was asked to read, other than a
  /// base, is still the one listed, and concludes it if not.
  /// \param task The directory.
  /// \param found Where to record the directory's entry.
  /// \return Nothing if it is; otherwise what is still to be read.
  ///
  auto check_listed(const scan_task& task, listing_t& found) -> std::optional<std::vector<scan_task>>;

  ///
  /// Whether an entry is the directory the previous listing has at its path.
  /// \param path The path.
  /// \param state The entry.
  /// \return True if both are a directory with the same identity.
  ///
  [[nodiscard]] auto is_listed_as(const std::filesystem::path& path, const entry& state) const -> bool;

  ///
  /// Records a directory that could not be read.
  /// \param directory The directory.
  /// \param error Why.
  ///
  auto record_error(const std::filesystem::path& directory, std::error_code error) -> void;

  ///
  /// Concludes a directory a partial pass was asked to read.
  /// \param visit Which.
  /// \param result What became of it.
  /// \param found What it holds.
  /// \param kept Its subdirectories left as they were listed.
  ///
  auto conclude(std::size_t visit, outcome result, listing_t found = {}, std::set<std::filesystem::path> kept = {})
    -> void;

  ///
  /// Whether nothing an earlier visit found contradicts a visit: that it lies
  /// beneath a directory read deeply, gone, replaced, or no longer there.
  /// \param index The visit.
  /// \param valid Which earlier visits count.
  /// \return True if it stands.
  ///
  [[nodiscard]] auto stands(std::size_t index, const std::vector<bool>& valid) const -> bool;

  ///
  /// What the previous listing had where a visit read.
  /// \param visit The visit.
  /// \param before Where to put it.
  ///
  auto collect_before(const visit_t& visit, listing_t& before) const -> void;

  std::span<const scan_root> roots_;
  const listing_t* previous_;
  notifier* watcher_;
  bool full_;

  std::mutex mutex_;
  std::vector<visit_t> visits_;
  std::vector<std::pair<std::size_t, std::filesystem::path>> failed_;
  std::vector<scan_error> errors_;

  std::atomic<std::size_t> pending_ = 0;
};

} // namespace arude::fs::detail
