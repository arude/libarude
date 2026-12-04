///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::config::document: one configuration file made of independent,
/// separately versioned sections, plus the file_format and if_missing enums it
/// takes.
///
/// A program reads and writes only the sections it knows. Everything else in
/// the file, comments included, is left as it is:
///
///     auto file = arude::config::document::load("app.toml", arude::config::if_missing::create);
///     auto network = file.get_or_default<network_v2>("network");
///     network.port = 8080;
///     file.set("network", network);
///     file.save("app.toml");
///
#pragma once

#include "arude/config/config_error.hpp"
#include "arude/config/detail/backend.hpp"
#include "arude/config/detail/codec.hpp"
#include "arude/config/section.hpp"

#include <rfl/Generic.hpp>

#include <cstdint>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <source_location>
#include <string>
#include <string_view>

namespace arude::config
{

///
/// The text formats a document can be stored in.
///
enum class file_format : std::uint8_t
{
  toml,
  json,
  xml
};

///
/// What document::load does when the file does not exist.
///
enum class if_missing : std::uint8_t
{
  ///
  /// Throw, with config_error::not_found.
  ///
  fail,

  ///
  /// Return an empty document, to be written by save().
  ///
  create
};

///
/// One configuration file, made of sections that are versioned independently.
///
/// Each section is a top-level table (TOML), member (JSON) or child of the root
/// element (XML), and carries its own "version" field. Reading upgrades an
/// older section through its type's upgrade chain; neither reading nor writing
/// ever touches a section written by a newer program.
///
/// Not thread safe. Two processes saving the same file can lose each other's
/// changes; nothing locks the file.
///
class document final
{
public:
  ///
  /// An empty document.
  /// \param format The format to_string() and save() write.
  ///
  explicit document(file_format format);

  ///
  /// Deep copy, comments included.
  ///
  document(const document& other);

  ///
  /// Defaulted move. The moved-from document is an empty one in the same
  /// format, and can be used as any other.
  ///
  document(document&& other) noexcept = default;

  ///
  /// Defaulted destructor.
  ///
  ~document() = default;

  ///
  /// Deep copy, comments included.
  ///
  auto operator=(const document& other) -> document&;

  ///
  /// Defaulted move. The moved-from document is left as the move constructor
  /// leaves it.
  ///
  auto operator=(document&& other) noexcept -> document& = default;

  ///
  /// Parses a document from text.
  /// \param text The file content; empty for an empty document.
  /// \param format The format the text is in.
  /// \throws arude::config::exception_t With invalid_payload if the text does not parse.
  ///
  [[nodiscard]] static auto parse(
    std::string_view text, file_format format, std::source_location loc = std::source_location::current()) -> document;

  ///
  /// Reads a document from a file, in the format its extension names.
  /// \param path A .toml, .json or .xml file.
  /// \param missing What to do if the file does not exist.
  /// \throws arude::config::exception_t With unsupported_format for the
  ///         extension, not_found for a missing file unless missing says to
  ///         create it, io_error where the file cannot be read, a directory
  ///         included, and invalid_payload where it does not parse.
  ///
  [[nodiscard]] static auto load(
    const std::filesystem::path& path,
    if_missing missing = if_missing::fail,
    std::source_location loc = std::source_location::current()) -> document;

  ///
  /// \param path A file name.
  /// \return The format its extension names, compared without regard to case.
  /// \throws arude::config::exception_t With unsupported_format for any other extension.
  ///
  [[nodiscard]] static auto format_of(
    const std::filesystem::path& path, std::source_location loc = std::source_location::current()) -> file_format;

  ///
  /// \return The format this document is written in.
  ///
  [[nodiscard]] auto format() const -> file_format;

  ///
  /// \param name Name of a section.
  /// \return Whether the document has a section of that name.
  /// \throws arude::config::exception_t With invalid_payload if it has an
  ///         entry of that name that is not a section, such as a top-level
  ///         TOML key holding a number.
  ///
  [[nodiscard]] auto contains(std::string_view name, std::source_location loc = std::source_location::current()) const
    -> bool;

  ///
  /// \param name Name of a section.
  /// \return The version the section is stored at, or nothing if there is no
  ///         such section or it has no readable version.
  /// \throws arude::config::exception_t As contains() does.
  ///
  [[nodiscard]] auto version(std::string_view name, std::source_location loc = std::source_location::current()) const
    -> std::optional<std::uint32_t>;

  ///
  /// Reads a section, upgrading it from an older version if T allows that.
  /// \tparam T The section type.
  /// \param name Name of the section.
  /// \throws arude::config::exception_t With not_found if there is no such
  ///         section, invalid_version if its version cannot be read as T, and
  ///         invalid_payload if its fields do not match T or the entry is not
  ///         a section. An exception from T's upgrade chain is passed on.
  ///
  template<section_c T>
  [[nodiscard]] auto get(std::string_view name, std::source_location loc = std::source_location::current()) const -> T;

  ///
  /// Like get(), but returns a default constructed T if there is no such section.
  /// \tparam T The section type.
  /// \param name Name of the section.
  /// \throws arude::config::exception_t As get() does, except for not_found.
  ///
  template<section_c T>
  [[nodiscard]] auto
  get_or_default(std::string_view name, std::source_location loc = std::source_location::current()) const -> T;

  ///
  /// Writes a section at T::version, replacing any section of that name.
  /// Comments on keys that are still there are kept; no other section changes.
  /// \tparam T The section type.
  /// \param name Name of the section.
  /// \param value The content to write.
  /// \throws arude::config::exception_t With invalid_version if the document
  ///         holds the section at a newer version, which is then left alone,
  ///         and invalid_payload if T has a field named "version", an
  ///         unsigned value larger than the largest std::int64_t, or values
  ///         nested deeper than a file is read back (32 levels, counting the
  ///         section as the first).
  ///
  template<section_c T>
  auto set(std::string_view name, const T& value, std::source_location loc = std::source_location::current()) -> void;

  ///
  /// Removes a section.
  /// \param name Name of the section.
  /// \return Whether there was one to remove.
  ///
  auto erase(std::string_view name) -> bool;

  ///
  /// \return The whole document as text.
  ///
  [[nodiscard]] auto to_string() const -> std::string;

  ///
  /// Writes the document to a file: to a temporary file next to it first, then
  /// renamed over it, so a reader never sees half a file. Where path is a
  /// symbolic link, the file it links to is written and the link stays.
  /// \param path Where to write. The format is this document's, whatever the extension.
  /// \throws arude::config::exception_t With io_error.
  ///
  auto save(const std::filesystem::path& path, std::source_location loc = std::source_location::current()) const
    -> void;

private:
  ///
  /// Takes over a parsed file.
  ///
  document(file_format format, std::unique_ptr<detail::backend> backend);

  ///
  /// \return The fields of a section, or nothing.
  ///
  [[nodiscard]] auto fields(std::string_view name) const -> std::optional<rfl::Generic>;

  ///
  /// Reads a section that is there.
  /// \tparam T The section type.
  /// \param name Name of the section.
  /// \param fields Its fields.
  /// \return The section, upgraded to T.
  ///
  template<section_c T>
  [[nodiscard]] auto read(std::string_view name, const rfl::Generic& fields) const -> T;

  ///
  /// \return The version a section is stored at.
  /// \throws arude::config::exception_t With invalid_version if it has none.
  ///
  [[nodiscard]] static auto required_version(std::string_view name, const rfl::Generic& fields) -> std::uint32_t;

  ///
  /// Writes fields at version, refusing to replace a newer section.
  ///
  auto store(std::string_view name, const rfl::Generic& fields, std::uint32_t version) -> void;

  file_format format_ = file_format::toml;

  // Null only once moved from, and then an empty document: read as one, and
  // given a backend by the first write.
  std::unique_ptr<detail::backend> backend_;
};

///
///
template<section_c T>
auto document::get(const std::string_view name, const std::source_location loc) const -> T
{
  return detail::at_call_site(
    loc,
    [this, name] -> T
    {
      const auto found = fields(name);
      if(!found.has_value())
      {
        throw exception_t{std::format("arude::config: there is no section '{}'.", name), config_error::not_found};
      }
      return read<T>(name, *found);
    });
}

///
///
template<section_c T>
auto document::get_or_default(const std::string_view name, const std::source_location loc) const -> T
{
  return detail::at_call_site(
    loc,
    [this, name] -> T
    {
      const auto found = fields(name);
      return found.has_value() ? read<T>(name, *found) : T{};
    });
}

///
///
template<section_c T>
auto document::set(const std::string_view name, const T& value, const std::source_location loc) -> void
{
  detail::at_call_site(loc, [this, name, &value] -> void { store(name, detail::encode(value, name), T::version); });
}

///
///
template<section_c T>
auto document::read(const std::string_view name, const rfl::Generic& fields) const -> T
{
  return detail::read_section<T>(fields, required_version(name, fields), backend_->text_scalars(), name);
}

} // namespace arude::config
