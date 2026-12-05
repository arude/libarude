///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// What to scan: arude::fs::scan_root, one directory with what to leave out
/// of it, arude::fs::filter_t, and arude::fs::scan_roots_c, a range of roots.
///
#pragma once

#include "arude/fs/entry.hpp"

#include <concepts>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace arude::fs
{

///
/// Decides which entries a scan records, beyond what the excludes leave out.
///
/// Called with each entry's path relative to its root's base and its state.
/// Returning false leaves the entry out, and for a directory everything
/// beneath it too, which is not even read. An empty filter records
/// everything.
///
/// A watch calls it from its scheduler's threads, several at once when the
/// scheduler runs work in parallel, so it must be safe to call concurrently.
///
using filter_t = std::function<bool(const std::filesystem::path& relative, const entry& state)>;

} // namespace arude::fs

namespace arude::fs::detail
{

///
/// One exclude of a scan_root, split into its components once rather than on
/// every entry it is tried on.
///
struct exclude_pattern final
{
  std::vector<std::filesystem::path::string_type> parts; ///< The components, "**" among them.
  bool anchored = false;         ///< Matched against the whole relative path, not only the name.
  bool directories_only = false; ///< Written with a trailing separator, so it matches directories only.
};

} // namespace arude::fs::detail

namespace arude::fs
{

///
/// One directory to scan or watch, with what to leave out of it.
///
/// The excludes are patterns in the style of a .gitignore, without its
/// negations. Each is matched against an entry's path relative to the base,
/// with '/' between components on every platform:
///
/// | Pattern          | Leaves out |
/// | ---------------- | ---------- |
/// | `.git`           | Anything named .git, at any depth. |
/// | `*.part`         | Anything whose name ends in .part, at any depth. |
/// | `cache/`         | Any directory named cache; a trailing '/' matches directories only. |
/// | `/incoming`      | incoming directly beneath the base; a leading '/' anchors it there. |
/// | <tt>photos/*/thumbs</tt> | thumbs two levels down in photos; a '/' within anchors it too. |
/// | <tt>**/\@eaDir</tt> | \@eaDir at any depth; "**" stands for any number of directories. |
///
/// `*` stands for any run of characters within one name and `?` for any one
/// character. Matching is case sensitive on every platform. An excluded
/// directory is not read, so nothing beneath it is scanned at all.
///
/// A watch takes several roots, and one may lie in a part another excludes.
/// That is how a tree of check boxes, as Windows Search's indexed locations
/// or a backup tool's file selection shows one, maps onto roots: each
/// checked directory whose parent is not checked is a root, and each
/// unchecked directory beneath it one of its anchored excludes.
///
/// \code{.cpp}
/// const auto roots = std::array{
///   arude::fs::scan_root{"/srv/media/movies", {"*.part", ".grab/"}},
///   arude::fs::scan_root{"/srv/media/shows", {"@eaDir", "/incoming"}},
///   arude::fs::scan_root{"/srv/media/shows/incoming/done"}, // Checked beneath one unchecked.
/// };
/// \endcode
///
class scan_root final
{
public:
  ///
  /// Ctor.
  /// \param base The directory. Kept lexically normalised, without a trailing
  ///        separator, and otherwise as given: a relative base gives relative
  ///        paths.
  /// \param excludes What to leave out, as described for the class.
  /// \param filter Which of the rest to record; everything if empty.
  ///
  explicit scan_root(const std::filesystem::path& base, std::vector<std::string> excludes = {}, filter_t filter = {});

  ///
  /// The directory.
  /// \return It, normalised as the ctor says.
  ///
  [[nodiscard]] auto base() const -> const std::filesystem::path&;

  ///
  /// What is left out.
  /// \return The excludes, as handed to the ctor.
  ///
  [[nodiscard]] auto excludes() const -> std::span<const std::string>;

  ///
  /// Which of the rest is recorded.
  /// \return The filter; empty if there is none.
  ///
  [[nodiscard]] auto filter() const -> const filter_t&;

  ///
  /// Whether a scan records an entry: whether no exclude matches it and the
  /// filter, if there is one, accepts it.
  /// \param relative The entry's path, relative to the base.
  /// \param state The entry.
  /// \return True if it is recorded.
  /// \throws What the filter throws.
  ///
  [[nodiscard]] auto includes(const std::filesystem::path& relative, const entry& state) const -> bool;

  ///
  /// Whether an exclude matches a path, whatever the filter would say.
  /// \param relative The path, relative to the base.
  /// \param type What is there, which decides whether an exclude written
  ///        with a trailing separator applies.
  /// \return True if one matches.
  ///
  [[nodiscard]] auto excluded(const std::filesystem::path& relative, entry_type type) const -> bool;

private:
  std::filesystem::path base_;
  std::vector<std::string> excludes_;
  std::vector<detail::exclude_pattern> patterns_;
  filter_t filter_;
};

///
/// A range of directories to watch: anything whose elements a scan_root can
/// be made from, scan_roots themselves or plain paths among them.
///
/// A single std::filesystem::path is not one, although it is a range of its
/// components: taking it for one would watch each component as a directory.
///
/// \tparam T The range.
///
template<typename T>
concept scan_roots_c = std::ranges::input_range<T> &&
                       std::constructible_from<scan_root, std::ranges::range_reference_t<T>> &&
                       !std::same_as<std::remove_cvref_t<T>, std::filesystem::path>;

} // namespace arude::fs

namespace arude::fs::detail
{

///
/// Copies a range of roots into the vector a watch keeps.
/// \param roots The roots.
/// \return A scan_root made from each, in order.
///
auto to_scan_roots(scan_roots_c auto&& roots) -> std::vector<scan_root>
{
  auto result = std::vector<scan_root>{};
  for(auto&& root : roots)
  {
    result.emplace_back(std::forward<decltype(root)>(root));
  }
  return result;
}

///
/// A path lexically normalised and without a trailing separator, as a
/// scan_root keeps its base.
/// \param path The path.
/// \return It, normalised.
///
[[nodiscard]] auto normal_path(const std::filesystem::path& path) -> std::filesystem::path;

///
/// Whether a path lies strictly beneath a directory.
/// \param path The path.
/// \param directory The directory.
/// \return True if it does; false for the directory itself.
///
[[nodiscard]] auto is_beneath(const std::filesystem::path& path, const std::filesystem::path& directory) -> bool;

///
/// Finds two roots of which one lies within the other, or is the other,
/// other than a root that lies where the other excludes it, which is how a
/// directory brought back beneath an excluded one is watched.
/// The bases are compared as absolute paths, lexically.
/// \param roots The roots.
/// \return The indexes of the first such pair, the outer first; nothing if
///         there is none.
///
[[nodiscard]] auto find_nested(std::span<const scan_root> roots) -> std::optional<std::pair<std::size_t, std::size_t>>;

} // namespace arude::fs::detail
