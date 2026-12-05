///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Helpers shared by the tests live in test/helpers/, one per file, in
/// namespace test_helpers. They are compiled into the main test binary by the
/// glob in CMakeLists.txt; a test target that lists its sources by hand, as
/// test/module does, has to name the matching .cpp itself.
///
#pragma once

#include <filesystem>
#include <source_location>
#include <string_view>

namespace test_helpers
{

///
/// A new directory under the system temporary directory, removed when it goes
/// away. Anything the test wrote into it goes with it.
///
/// The directory is named for the test plus a random suffix, and is always
/// created afresh: two instances never share one, whether they are in one
/// process, in two binaries ctest runs at once, or in two builds testing on the
/// same machine. Nothing already in the temporary directory is touched.
///
class temp_directory final
{
public: // Structors / Operators
  ///
  /// Creates a directory that did not exist before, named `<name>_<suffix>`
  /// with sixteen random hex digits as the suffix.
  /// \param name Readable part of the name. It need not be unique, but naming
  ///   it for the test lets a directory left behind by a crash be traced back.
  ///   Not retained.
  /// \param location Where the helper was called from; leave it defaulted.
  /// \throws arude::exception If every name tried was already taken.
  /// \throws std::filesystem::filesystem_error If the directory cannot be created.
  ///
  explicit temp_directory(std::string_view name, std::source_location location = std::source_location::current());

  ///
  /// Removes the directory and everything in it.
  ///
  ~temp_directory();

  temp_directory(const temp_directory&) = delete;
  temp_directory(temp_directory&&) = delete;
  auto operator=(const temp_directory&) -> temp_directory& = delete;
  auto operator=(temp_directory&&) -> temp_directory& = delete;

public: // Accessors
  ///
  /// Returns the directory itself.
  /// \return The path, different for every instance.
  ///
  [[nodiscard]] auto path() const -> const std::filesystem::path&;

  ///
  /// Returns the path of a file in the directory.
  /// \param name File name.
  /// \return The path, whether or not anything is there.
  ///
  [[nodiscard]] auto file(std::string_view name) const -> std::filesystem::path;

private: // Variables
  std::filesystem::path path_;
};

} // namespace test_helpers
