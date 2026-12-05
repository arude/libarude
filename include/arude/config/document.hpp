///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::config::document: one configuration file, and the file_format,
/// if_missing and part_mode enums it takes.
///
/// A multi-part file is made of independent, separately versioned sections. A
/// program reads and writes only the sections it knows, and everything else in
/// the file, comments included, is left as it is:
///
///     auto file = arude::config::document::load("app.toml", arude::config::if_missing::create);
///     auto network = file.get_or_default<network_v2>("network");
///     network.port = 8080;
///     file.set("network", network);
///     file.save(); // Back to app.toml.
///
/// A single-part file is one struct, its fields and version at the top level,
/// read and written by the same members without a section name:
///
///     auto file = arude::config::document::load(
///       "network.toml", arude::config::if_missing::create, arude::config::part_mode::single);
///     auto network = file.get_or_default<network_v2>();
///     file.set(network);
///     file.save();
///
#pragma once

#include "arude/config/config_error.hpp"
#include "arude/config/detail/backend.hpp"
#include "arude/config/detail/codec.hpp"
#include "arude/config/section.hpp"

#include <rfl/Generic.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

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
/// How many structs a document holds.
///
enum class part_mode : std::uint8_t
{
  ///
  /// Any number of sections, each a struct under its own name. The members
  /// taking a section name are the ones to use.
  ///
  multiple,

  ///
  /// One struct, its fields and version at the top level of the file. The
  /// members taking no section name are the ones to use.
  ///
  single
};

///
/// One configuration file, holding sections or a single struct as its
/// part_mode says.
///
/// Each section is a top-level table (TOML), member (JSON) or child of the root
/// element (XML), and carries its own "version" field; a single part is the top
/// level itself. Reading upgrades an older part through its type's upgrade
/// chain; set_as() writes one as an older version, for an older program.
/// Neither reading nor writing ever touches a part written by a newer
/// program.
///
/// Each member reading or writing a part comes twice: with a section name, for
/// a multi-part document, and without one, for a single-part document. Calling
/// one on a document in the other mode throws config_error::wrong_part_mode
/// rather than guessing what was meant.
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
  /// \param parts Whether it holds sections or one struct.
  ///
  explicit document(file_format format, part_mode parts = part_mode::multiple);

  ///
  /// Deep copy, comments included.
  ///
  document(const document& other);

  ///
  /// Moves the content. The moved-from document is an empty one in the same
  /// format and part mode, loaded from no file, and can be used as any other.
  ///
  document(document&& other) noexcept;

  ///
  /// Defaulted destructor.
  ///
  ~document() = default;

  ///
  /// Deep copy, comments included.
  ///
  auto operator=(const document& other) -> document&;

  ///
  /// Moves the content. The moved-from document is left as the move
  /// constructor leaves it.
  ///
  auto operator=(document&& other) noexcept -> document&;

  ///
  /// Parses a document from text.
  /// \param text The file content; empty for an empty document.
  /// \param format The format the text is in.
  /// \param parts Whether the text holds sections or one struct.
  /// \param loc Call site carried by the exception. Defaulted; pass nothing.
  /// \throws arude::config::exception_t With invalid_payload if the text does not parse.
  ///
  [[nodiscard]] static auto parse(
    std::string_view text,
    file_format format,
    part_mode parts = part_mode::multiple,
    std::source_location loc = std::source_location::current()) -> document;

  ///
  /// Parses a document from bytes, as storage other than a file holds them:
  /// a device, a network connection, a buffer.
  /// \param bytes The file content, the UTF-8 text parse(text) takes; empty
  ///        for an empty document. Padding a fixed-size storage adds after
  ///        the content is the caller's to cut off.
  /// \param format The format the bytes are in.
  /// \param parts Whether the bytes hold sections or one struct.
  /// \param loc Call site carried by the exception. Defaulted; pass nothing.
  /// \throws arude::config::exception_t With invalid_payload if the bytes do not parse.
  ///
  [[nodiscard]] static auto parse(
    std::span<const std::byte> bytes,
    file_format format,
    part_mode parts = part_mode::multiple,
    std::source_location loc = std::source_location::current()) -> document;

  ///
  /// Reads a document from a file, in the format its extension names, and
  /// remembers the file for save().
  /// \param path A .toml, .json or .xml file.
  /// \param missing What to do if the file does not exist.
  /// \param parts Whether the file holds sections or one struct.
  /// \param loc Call site carried by the exception. Defaulted; pass nothing.
  /// \throws arude::config::exception_t With unsupported_format for the
  ///         extension, not_found for a missing file unless missing says to
  ///         create it, io_error where the file cannot be read, a directory
  ///         included, and invalid_payload where it does not parse.
  ///
  [[nodiscard]] static auto load(
    const std::filesystem::path& path,
    if_missing missing = if_missing::fail,
    part_mode parts = part_mode::multiple,
    std::source_location loc = std::source_location::current()) -> document;

  ///
  /// \param path A file name.
  /// \param loc Call site carried by the exception. Defaulted; pass nothing.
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
  /// \return Whether this document holds sections or one struct.
  ///
  [[nodiscard]] auto parts() const -> part_mode;

  ///
  /// \return The file the document was loaded from, which save() writes;
  ///         empty for a document made or parsed in memory.
  ///
  [[nodiscard]] auto path() const -> const std::filesystem::path&;

  ///
  /// \param name Name of a section.
  /// \param loc Call site carried by the exception. Defaulted; pass nothing.
  /// \return Whether the document has a section of that name.
  /// \throws arude::config::exception_t With wrong_part_mode for a
  ///         single-part document, and invalid_payload if it has an entry of
  ///         that name that is not a section, such as a top-level TOML key
  ///         holding a number.
  ///
  [[nodiscard]] auto contains(std::string_view name, std::source_location loc = std::source_location::current()) const
    -> bool;

  ///
  /// \param loc Call site carried by the exception. Defaulted; pass nothing.
  /// \return Whether the single-part document holds anything: false for an
  ///         empty file, or one holding only comments.
  /// \throws arude::config::exception_t With wrong_part_mode for a
  ///         multi-part document, and invalid_payload if the top level does
  ///         not hold fields.
  ///
  [[nodiscard]] auto contains(std::source_location loc = std::source_location::current()) const -> bool;

  ///
  /// \param name Name of a section.
  /// \param loc Call site carried by the exception. Defaulted; pass nothing.
  /// \return The version the section is stored at, or nothing if there is no
  ///         such section or it has no readable version.
  /// \throws arude::config::exception_t As contains(name) does.
  ///
  [[nodiscard]] auto version(std::string_view name, std::source_location loc = std::source_location::current()) const
    -> std::optional<std::uint32_t>;

  ///
  /// \param loc Call site carried by the exception. Defaulted; pass nothing.
  /// \return The version the single part is stored at, or nothing if the
  ///         document is empty or has no readable version.
  /// \throws arude::config::exception_t As contains() does.
  ///
  [[nodiscard]] auto version(std::source_location loc = std::source_location::current()) const
    -> std::optional<std::uint32_t>;

  ///
  /// Reads a section, upgrading it from an older version if T allows that.
  /// \tparam T The section type.
  /// \param name Name of the section.
  /// \param loc Call site carried by the exception. Defaulted; pass nothing.
  /// \throws arude::config::exception_t With wrong_part_mode for a
  ///         single-part document, not_found if there is no such section,
  ///         invalid_version if its version cannot be read as T, and
  ///         invalid_payload if its fields do not match T or the entry is not
  ///         a section. An exception from T's upgrade chain is passed on.
  ///
  template<section_c T>
  [[nodiscard]] auto get(std::string_view name, std::source_location loc = std::source_location::current()) const -> T;

  ///
  /// Reads the single part, upgrading it from an older version if T allows that.
  /// \tparam T The type of the part.
  /// \param loc Call site carried by the exception. Defaulted; pass nothing.
  /// \throws arude::config::exception_t As get(name) does, but with
  ///         wrong_part_mode for a multi-part document, and not_found for an
  ///         empty one.
  ///
  template<section_c T>
  [[nodiscard]] auto get(std::source_location loc = std::source_location::current()) const -> T;

  ///
  /// Like get(name), but returns a default constructed T if there is no such section.
  /// \tparam T The section type.
  /// \param name Name of the section.
  /// \param loc Call site carried by the exception. Defaulted; pass nothing.
  /// \throws arude::config::exception_t As get(name) does, except for not_found.
  ///
  template<section_c T>
  [[nodiscard]] auto
  get_or_default(std::string_view name, std::source_location loc = std::source_location::current()) const -> T;

  ///
  /// Like get(), but returns a default constructed T if the document is empty.
  /// \tparam T The type of the part.
  /// \param loc Call site carried by the exception. Defaulted; pass nothing.
  /// \throws arude::config::exception_t As get() does, except for not_found.
  ///
  template<section_c T>
  [[nodiscard]] auto get_or_default(std::source_location loc = std::source_location::current()) const -> T;

  ///
  /// Writes a section at T::version, replacing any section of that name.
  /// Comments on keys that are still there are kept; no other section changes.
  /// \tparam T The section type.
  /// \param name Name of the section.
  /// \param value The content to write.
  /// \param loc Call site carried by the exception. Defaulted; pass nothing.
  /// \throws arude::config::exception_t With wrong_part_mode for a
  ///         single-part document, invalid_version if the document holds the
  ///         section at a newer version, which is then left alone, and
  ///         invalid_payload if T has a field named "version", an unsigned
  ///         value larger than the largest std::int64_t, or values nested
  ///         deeper than a file is read back (32 levels, counting the section
  ///         as the first).
  ///
  template<section_c T>
  auto set(std::string_view name, const T& value, std::source_location loc = std::source_location::current()) -> void;

  ///
  /// Writes the single part at T::version, replacing everything in the file
  /// but the comment heading it. Comments on keys that are still there are kept.
  /// \tparam T The type of the part.
  /// \param value The content to write.
  /// \param loc Call site carried by the exception. Defaulted; pass nothing.
  /// \throws arude::config::exception_t As set(name, value) does, but with
  ///         wrong_part_mode for a multi-part document, and counting T's
  ///         fields as the first level.
  ///
  template<section_c T>
  auto set(const T& value, std::source_location loc = std::source_location::current()) -> void;

  ///
  /// Writes a section as an older version of its type, for an older program
  /// to read: value is converted down its type's chain by each step's
  /// downgrade(), and written at Target::version. What Target has no field
  /// for is lost; reading the section back as the newer type upgrades it.
  ///
  /// Unlike set(), this replaces a section at any version up to value's,
  /// since the caller knows them all and asks for the older one on purpose.
  /// A section newer than value's type is still left alone.
  ///
  /// \tparam Target The version to write: value's own type, or one before it
  ///         that its chain reaches through downgradable_c steps.
  /// \param name Name of the section.
  /// \param value The content to write, as the program holds it.
  /// \param loc Call site carried by the exception. Defaulted; pass nothing.
  /// \throws arude::config::exception_t As set(name, value) does, but with
  ///         invalid_version only for a section newer than value's type. An
  ///         exception from a downgrade() is passed on, the document unchanged.
  ///
  template<section_c Target>
  auto set_as(
    std::string_view name,
    const downgradable_to_c<Target> auto& value,
    std::source_location loc = std::source_location::current()) -> void;

  ///
  /// Writes the single part as an older version of its type, as set_as(name,
  /// value) writes a section.
  /// \tparam Target The version to write: value's own type, or one before it
  ///         that its chain reaches through downgradable_c steps.
  /// \param value The content to write, as the program holds it.
  /// \param loc Call site carried by the exception. Defaulted; pass nothing.
  /// \throws arude::config::exception_t As set_as(name, value) does, but with
  ///         wrong_part_mode for a multi-part document, and counting the
  ///         fields as the first level.
  ///
  template<section_c Target>
  auto set_as(const downgradable_to_c<Target> auto& value, std::source_location loc = std::source_location::current())
    -> void;

  ///
  /// Removes a section.
  /// \param name Name of the section.
  /// \param loc Call site carried by the exception. Defaulted; pass nothing.
  /// \return Whether there was one to remove.
  /// \throws arude::config::exception_t With wrong_part_mode for a single-part document.
  ///
  auto erase(std::string_view name, std::source_location loc = std::source_location::current()) -> bool;

  ///
  /// Empties the single-part document, but for the comment heading the file.
  /// \param loc Call site carried by the exception. Defaulted; pass nothing.
  /// \return Whether there was anything to remove.
  /// \throws arude::config::exception_t With wrong_part_mode for a multi-part document.
  ///
  auto erase(std::source_location loc = std::source_location::current()) -> bool;

  ///
  /// \return The whole document as text.
  ///
  [[nodiscard]] auto to_string() const -> std::string;

  ///
  /// \return The whole document as bytes, the UTF-8 text to_string() returns,
  ///         for storage that holds bytes. Rewriting a part with the value it
  ///         holds leaves them unchanged, so comparing them with the bytes
  ///         read tells whether there is anything to write.
  ///
  [[nodiscard]] auto to_bytes() const -> std::vector<std::byte>;

  ///
  /// Writes the document back to the file it was loaded from, as save(path) writes.
  /// \param loc Call site carried by the exception. Defaulted; pass nothing.
  /// \throws arude::config::exception_t With io_error, also for a document
  ///         loaded from no file, as one made or parsed in memory is.
  ///
  auto save(std::source_location loc = std::source_location::current()) const -> void;

  ///
  /// Writes the document to a file: to a temporary file next to it first, then
  /// renamed over it, so a reader never sees half a file. Where path is a
  /// symbolic link, the file it links to is written and the link stays.
  /// \param path Where to write, which need not be the file the document was
  ///        loaded from; path() stays as it is. The format is this document's,
  ///        whatever the extension.
  /// \param loc Call site carried by the exception. Defaulted; pass nothing.
  /// \throws arude::config::exception_t With io_error.
  ///
  auto save(const std::filesystem::path& path, std::source_location loc = std::source_location::current()) const
    -> void;

private:
  ///
  /// The name a single part goes by in error messages, which name the section.
  ///
  static constexpr auto single_part_name = std::string_view{"(single part)"};

  ///
  /// Takes over a parsed file.
  ///
  document(file_format format, part_mode parts, std::unique_ptr<detail::backend> backend);

  ///
  /// \throws arude::config::exception_t With wrong_part_mode unless the document is in expected mode.
  ///
  auto require(part_mode expected) const -> void;

  ///
  /// \return The fields of a section, or nothing.
  ///
  [[nodiscard]] auto fields(std::string_view name) const -> std::optional<rfl::Generic>;

  ///
  /// \return The fields of the single part, or nothing if the document is empty.
  ///
  [[nodiscard]] auto fields() const -> std::optional<rfl::Generic>;

  ///
  /// Reads a part that is there.
  /// \tparam T The type of the part.
  /// \param name Name of the section, or single_part_name.
  /// \param fields Its fields.
  /// \return The part, upgraded to T.
  ///
  template<section_c T>
  [[nodiscard]] auto read(std::string_view name, const rfl::Generic& fields) const -> T;

  ///
  /// \return The version a part is stored at.
  /// \throws arude::config::exception_t With invalid_version if it has none.
  ///
  [[nodiscard]] static auto required_version(std::string_view name, const rfl::Generic& fields) -> std::uint32_t;

  ///
  /// Checks that fields can be written over existing at version, and adds the version.
  /// \param name Name of the section, or single_part_name.
  /// \param fields The fields to write.
  /// \param version The version to write them at.
  /// \param known The newest version the caller knows, at least version;
  ///        existing at a newer one is refused.
  /// \param existing What the document holds there now, if anything.
  /// \param level The level of fields, as detail::max_depth counts it: 1 for
  ///        a section, 0 for a single part.
  /// \return fields with the version first.
  ///
  [[nodiscard]] static auto versioned(
    std::string_view name,
    const rfl::Generic& fields,
    std::uint32_t version,
    std::uint32_t known,
    const std::optional<rfl::Generic>& existing,
    std::size_t level) -> rfl::Generic;

  ///
  /// Writes fields as a section at version, refusing to replace one newer than known.
  ///
  auto store(std::string_view name, const rfl::Generic& fields, std::uint32_t version, std::uint32_t known) -> void;

  ///
  /// Writes fields as the single part at version, refusing to replace one newer than known.
  ///
  auto store(const rfl::Generic& fields, std::uint32_t version, std::uint32_t known) -> void;

  ///
  /// \return The backend, made for an empty document if this one was moved from.
  ///
  auto writable_backend() -> detail::backend&;

  file_format format_ = file_format::toml;
  part_mode parts_ = part_mode::multiple;
  std::filesystem::path path_;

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
      require(part_mode::multiple);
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
auto document::get(const std::source_location loc) const -> T
{
  return detail::at_call_site(
    loc,
    [this] -> T
    {
      require(part_mode::single);
      const auto found = fields();
      if(!found.has_value())
      {
        throw exception_t{"arude::config: the single-part document is empty.", config_error::not_found};
      }
      return read<T>(single_part_name, *found);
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
      require(part_mode::multiple);
      const auto found = fields(name);
      return found.has_value() ? read<T>(name, *found) : T{};
    });
}

///
///
template<section_c T>
auto document::get_or_default(const std::source_location loc) const -> T
{
  return detail::at_call_site(
    loc,
    [this] -> T
    {
      require(part_mode::single);
      const auto found = fields();
      return found.has_value() ? read<T>(single_part_name, *found) : T{};
    });
}

///
///
template<section_c T>
auto document::set(const std::string_view name, const T& value, const std::source_location loc) -> void
{
  detail::at_call_site(
    loc,
    [this, name, &value] -> void
    {
      require(part_mode::multiple);
      store(name, detail::encode(value, name), T::version, T::version);
    });
}

///
///
template<section_c T>
auto document::set(const T& value, const std::source_location loc) -> void
{
  detail::at_call_site(
    loc,
    [this, &value] -> void
    {
      require(part_mode::single);
      store(detail::encode(value, single_part_name), T::version, T::version);
    });
}

///
///
template<section_c Target>
auto document::set_as(
  const std::string_view name, const downgradable_to_c<Target> auto& value, const std::source_location loc) -> void
{
  detail::at_call_site(
    loc,
    [this, name, &value] -> void
    {
      using source_t = std::remove_cvref_t<decltype(value)>;
      require(part_mode::multiple);
      store(name, detail::encode(detail::downgrade_section<Target>(value), name), Target::version, source_t::version);
    });
}

///
///
template<section_c Target>
auto document::set_as(const downgradable_to_c<Target> auto& value, const std::source_location loc) -> void
{
  detail::at_call_site(
    loc,
    [this, &value] -> void
    {
      using source_t = std::remove_cvref_t<decltype(value)>;
      require(part_mode::single);
      store(
        detail::encode(detail::downgrade_section<Target>(value), single_part_name), Target::version, source_t::version);
    });
}

///
///
template<section_c T>
auto document::read(const std::string_view name, const rfl::Generic& fields) const -> T
{
  return detail::read_section<T>(fields, required_version(name, fields), backend_->text_scalars(), name);
}

} // namespace arude::config
