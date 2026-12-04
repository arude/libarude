///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The interface a file format implements, and the functions that create one.
///
/// A backend owns the parsed file in its own library's document type, so that
/// comments and everything the program does not know about survive. It trades
/// sections as rfl::Generic, which keeps toml11, jsoncpp and pugixml out of
/// every header.
///
#pragma once

#include <rfl/Generic.hpp>

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace arude::config::detail
{

///
/// How deep a file may nest. A value's level is the length of its path from
/// the top of the file: a section is at level 1, and each field or array
/// element one level below the value holding it. A file with a value deeper
/// than this is refused, because the parsers recurse once per level and would
/// otherwise overflow the stack on a short hostile file.
///
/// No real configuration comes near it. It is kept this low because toml11
/// takes about 8 KB of stack a level even optimised, and a file at the limit
/// must still parse on a 512 KB thread stack, the default for a secondary
/// thread on macOS.
///
inline constexpr auto max_depth = std::size_t{32};

///
/// One parsed file in one format.
///
class backend
{
public:
  ///
  /// Deleted through the base by arude::config::document.
  ///
  virtual ~backend() = default;

  ///
  /// \return A deep copy, comments included.
  ///
  [[nodiscard]] virtual auto clone() const -> std::unique_ptr<backend> = 0;

  ///
  /// \return Whether every scalar is stored as text, as in XML, so that a
  ///         reader has to parse numbers and booleans from it.
  ///
  [[nodiscard]] virtual auto text_scalars() const -> bool = 0;

  ///
  /// \param name Name of a top-level section.
  /// \return The section's fields, or nothing if there is no such section.
  /// \throws arude::config::exception_t If the entry exists but is not a section.
  ///
  [[nodiscard]] virtual auto section(std::string_view name) const -> std::optional<rfl::Generic> = 0;

  ///
  /// Replaces a section, or adds it at the end. Comments on keys that exist in
  /// both the old and the new section are kept; everything outside the section
  /// is untouched.
  ///
  /// \param name Name of the top-level section.
  /// \param fields An rfl::Generic object; null values are left out.
  ///
  virtual auto section(std::string_view name, const rfl::Generic& fields) -> void = 0;

  ///
  /// \param name Name of a top-level section.
  /// \return Whether there was such a section to remove.
  ///
  virtual auto erase(std::string_view name) -> bool = 0;

  ///
  /// \return The whole file as one rfl::Generic object: its top-level
  ///         entries as fields, as a single-part document reads them.
  /// \throws arude::config::exception_t If the top level is not an object,
  ///         such as an XML root element holding only text.
  ///
  [[nodiscard]] virtual auto root() const -> rfl::Generic = 0;

  ///
  /// Replaces every top-level entry with the fields of an object. Comments on
  /// keys that exist in both are kept, as is the comment heading the file.
  /// \param fields An rfl::Generic object; null values are left out.
  ///
  virtual auto root(const rfl::Generic& fields) -> void = 0;

  ///
  /// Removes every top-level entry, keeping the comment heading the file.
  /// \return Whether there was any to remove.
  ///
  virtual auto clear() -> bool = 0;

  ///
  /// \return The whole file as text.
  ///
  [[nodiscard]] virtual auto render() const -> std::string = 0;

protected:
  ///
  /// Only constructed as part of a derived backend.
  ///
  backend() = default;

  ///
  /// Defaulted copy constructor. Protected, as the other three are, so a
  /// backend is copied through clone() and never sliced.
  ///
  backend(const backend&) = default;

  ///
  /// Defaulted move constructor.
  ///
  backend(backend&&) = default;

  ///
  /// Defaulted copy assignment.
  ///
  auto operator=(const backend&) -> backend& = default;

  ///
  /// Defaulted move assignment.
  ///
  auto operator=(backend&&) -> backend& = default;
};

///
/// \param text TOML text; empty for a new file.
/// \throws arude::config::exception_t If the text does not parse.
///
[[nodiscard]] auto make_toml_backend(std::string_view text) -> std::unique_ptr<backend>;

///
/// \param text JSON text, comments allowed; empty for a new file.
/// \throws arude::config::exception_t If the text does not parse or is not an object.
///
[[nodiscard]] auto make_json_backend(std::string_view text) -> std::unique_ptr<backend>;

///
/// \param text XML text; empty for a new file with a root element named config.
/// \throws arude::config::exception_t If the text does not parse.
///
[[nodiscard]] auto make_xml_backend(std::string_view text) -> std::unique_ptr<backend>;

} // namespace arude::config::detail
