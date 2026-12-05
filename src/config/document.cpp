///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "arude/config/document.hpp"

#include "arude/config/config_error.hpp"
#include "arude/config/detail/backend.hpp"
#include "arude/config/detail/codec.hpp"

#include <rfl/Generic.hpp>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <iterator>
#include <memory>
#include <optional>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace arude::config
{

namespace
{

inline constexpr auto version_key = std::string_view{"version"};

///
///
auto make_backend(const std::string_view text, const file_format format) -> std::unique_ptr<detail::backend>
{
  switch(format)
  {
  case file_format::toml: return detail::make_toml_backend(text);
  case file_format::json: return detail::make_json_backend(text);
  case file_format::xml: return detail::make_xml_backend(text);
  }
  throw exception_t{"arude::config: unknown file format.", config_error::unsupported_format};
}

///
///
auto stored_version(const rfl::Generic& fields) -> std::optional<std::uint32_t>
{
  const auto* const object = std::get_if<rfl::Generic::Object>(&fields.get());
  if(object == nullptr)
  {
    return std::nullopt;
  }
  const auto value = object->get(std::string{version_key});
  if(!value)
  {
    return std::nullopt;
  }
  if(const auto* const number = std::get_if<std::int64_t>(&value->get()))
  {
    return std::in_range<std::uint32_t>(*number) ? std::optional{static_cast<std::uint32_t>(*number)} : std::nullopt;
  }
  if(const auto* const text = std::get_if<std::string>(&value->get()))
  {
    const auto number = detail::number_from_text<std::uint32_t>(*text);
    return number ? std::optional{number.value()} : std::nullopt;
  }
  return std::nullopt;
}

///
///
auto read_file(const std::filesystem::path& path, const std::source_location loc) -> std::string
{
  const auto cannot_read = [&path, &loc] -> exception_t
  { return exception_t{std::format("arude::config: cannot read '{}'.", path.string()), config_error::io_error, loc}; };
  // A directory opens as a stream on some platforms and fails on its first read.
  if(auto error = std::error_code{}; std::filesystem::is_directory(path, error))
  {
    throw cannot_read();
  }
  auto stream = std::ifstream{path, std::ios::binary};
  if(!stream)
  {
    throw cannot_read();
  }
  try
  {
    auto text = std::string{std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
    if(stream.bad())
    {
      throw cannot_read();
    }
    return text;
  }
  catch(const std::ios_base::failure&)
  {
    // libstdc++'s file buffer throws a read error rather than report it.
    throw cannot_read();
  }
}

///
/// \param path Where save() was asked to write.
/// \param loc The caller's location, for the error.
/// \return Where it writes: path, or the file path links to, so that renaming
///         the new file into place leaves a link a link.
/// \throws arude::config::exception_t With io_error for a link that leads nowhere.
///
auto save_target(const std::filesystem::path& path, const std::source_location loc) -> std::filesystem::path
{
  auto error = std::error_code{};
  if(!std::filesystem::is_symlink(path, error))
  {
    return path;
  }
  auto target = std::filesystem::canonical(path, error);
  if(error)
  {
    throw exception_t{
      std::format("arude::config: cannot follow the link '{}': {}", path.string(), error.message()),
      config_error::io_error,
      loc};
  }
  return target;
}

///
/// \param value A value, or the whole section at level 1.
/// \param level The value's level, as detail::max_depth counts it.
/// \return Whether every format reads value back: nothing in it below
///         max_depth, and no array at it, as TOML counts an array's elements
///         a level down as soon as it opens.
///
// Recursive, but never past max_depth.
// NOLINTBEGIN(misc-no-recursion)
auto readable_depth(const rfl::Generic& value, const std::size_t level) -> bool
{
  if(level > detail::max_depth)
  {
    return false;
  }
  if(const auto* const array = std::get_if<rfl::Generic::Array>(&value.get()))
  {
    return level < detail::max_depth &&
           std::ranges::all_of(
             *array, [level](const rfl::Generic& element) -> bool { return readable_depth(element, level + 1); });
  }
  if(const auto* const object = std::get_if<rfl::Generic::Object>(&value.get()))
  {
    return std::ranges::all_of(
      *object, [level](const auto& field) -> bool { return readable_depth(field.second, level + 1); });
  }
  return true;
}
// NOLINTEND(misc-no-recursion)

} // namespace

///
///
document::document(const file_format format, const part_mode parts)
  : format_{format}
  , parts_{parts}
  , backend_{make_backend({}, format)}
{
}

///
///
document::document(const document& other)
  : format_{other.format_}
  , parts_{other.parts_}
  , path_{other.path_}
  , backend_{other.backend_ != nullptr ? other.backend_->clone() : nullptr}
{
}

///
///
document::document(document&& other) noexcept
  : format_{other.format_}
  , parts_{other.parts_}
  , path_{std::exchange(other.path_, {})}
  , backend_{std::move(other.backend_)}
{
}

///
///
auto document::operator=(const document& other) -> document&
{
  if(this != &other)
  {
    backend_ = other.backend_ != nullptr ? other.backend_->clone() : nullptr;
    format_ = other.format_;
    parts_ = other.parts_;
    path_ = other.path_;
  }
  return *this;
}

///
///
auto document::operator=(document&& other) noexcept -> document&
{
  if(this != &other)
  {
    format_ = other.format_;
    parts_ = other.parts_;
    // Taken rather than moved, so the moved-from document is guaranteed to
    // have no file, and its save() cannot overwrite this one's.
    path_ = std::exchange(other.path_, {});
    backend_ = std::move(other.backend_);
  }
  return *this;
}

///
///
auto document::parse(
  const std::string_view text, const file_format format, const part_mode parts, const std::source_location loc)
  -> document
{
  return detail::at_call_site(
    loc, [text, format, parts] -> document { return document{format, parts, make_backend(text, format)}; });
}

///
///
auto document::parse(
  const std::span<const std::byte> bytes,
  const file_format format,
  const part_mode parts,
  const std::source_location loc) -> document
{
  // A char may alias any object, so reading the bytes as chars is defined.
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
  const auto text = std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
  return parse(text, format, parts, loc);
}

///
///
auto document::load(
  const std::filesystem::path& path, const if_missing missing, const part_mode parts, const std::source_location loc)
  -> document
{
  const auto format = format_of(path, loc);
  auto error = std::error_code{};
  if(!std::filesystem::exists(path, error))
  {
    if(error)
    {
      // Whether the file is there could not be told, which is not the same
      // as its not being there: if_missing::create must not stand in for it.
      throw exception_t{
        std::format("arude::config: cannot tell whether '{}' exists: {}", path.string(), error.message()),
        config_error::io_error,
        loc};
    }
    if(missing == if_missing::create)
    {
      auto created = document{format, parts};
      created.path_ = path;
      return created;
    }
    throw exception_t{std::format("arude::config: '{}' does not exist.", path.string()), config_error::not_found, loc};
  }
  auto loaded = parse(read_file(path, loc), format, parts, loc);
  loaded.path_ = path;
  return loaded;
}

///
///
auto document::format_of(const std::filesystem::path& path, const std::source_location loc) -> file_format
{
  auto extension = path.extension().string();
  std::ranges::transform(
    extension,
    extension.begin(),
    [](const char c) -> char { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
  if(extension == ".toml")
  {
    return file_format::toml;
  }
  if(extension == ".json")
  {
    return file_format::json;
  }
  if(extension == ".xml")
  {
    return file_format::xml;
  }
  throw exception_t{
    std::format("arude::config: '{}' is not a .toml, .json or .xml file.", path.string()),
    config_error::unsupported_format,
    loc};
}

///
///
auto document::format() const -> file_format
{
  return format_;
}

///
///
auto document::parts() const -> part_mode
{
  return parts_;
}

///
///
auto document::path() const -> const std::filesystem::path&
{
  return path_;
}

///
///
auto document::contains(const std::string_view name, const std::source_location loc) const -> bool
{
  return detail::at_call_site(
    loc,
    [this, name] -> bool
    {
      require(part_mode::multiple);
      return fields(name).has_value();
    });
}

///
///
auto document::contains(const std::source_location loc) const -> bool
{
  return detail::at_call_site(
    loc,
    [this] -> bool
    {
      require(part_mode::single);
      return fields().has_value();
    });
}

///
///
auto document::version(const std::string_view name, const std::source_location loc) const
  -> std::optional<std::uint32_t>
{
  return detail::at_call_site(
    loc,
    [this, name] -> std::optional<std::uint32_t>
    {
      require(part_mode::multiple);
      const auto found = fields(name);
      return found ? stored_version(*found) : std::nullopt;
    });
}

///
///
auto document::version(const std::source_location loc) const -> std::optional<std::uint32_t>
{
  return detail::at_call_site(
    loc,
    [this] -> std::optional<std::uint32_t>
    {
      require(part_mode::single);
      const auto found = fields();
      return found ? stored_version(*found) : std::nullopt;
    });
}

///
///
auto document::erase(const std::string_view name, const std::source_location loc) -> bool
{
  return detail::at_call_site(
    loc,
    [this, name] -> bool
    {
      require(part_mode::multiple);
      return backend_ != nullptr && backend_->erase(name);
    });
}

///
///
auto document::erase(const std::source_location loc) -> bool
{
  return detail::at_call_site(
    loc,
    [this] -> bool
    {
      require(part_mode::single);
      return backend_ != nullptr && backend_->clear();
    });
}

///
///
auto document::to_string() const -> std::string
{
  // A moved-from document has no backend, and is an empty one.
  return backend_ != nullptr ? backend_->render() : make_backend({}, format_)->render();
}

///
///
auto document::to_bytes() const -> std::vector<std::byte>
{
  const auto text = to_string();
  const auto bytes = std::as_bytes(std::span{text});
  return {bytes.begin(), bytes.end()};
}

///
///
auto document::save(const std::source_location loc) const -> void
{
  if(path_.empty())
  {
    throw exception_t{
      "arude::config: the document was loaded from no file; name the file to save it to.", config_error::io_error, loc};
  }
  save(path_, loc);
}

///
///
auto document::save(const std::filesystem::path& path, const std::source_location loc) const -> void
{
  const auto target = save_target(path, loc);
  const auto text = to_string();
  auto temporary = target;
  temporary += ".tmp";
  auto error = std::error_code{};
  {
    auto stream = std::ofstream{temporary, std::ios::binary | std::ios::trunc};
    stream.write(text.data(), static_cast<std::streamsize>(text.size()));
    stream.close();
    if(!stream)
    {
      std::filesystem::remove(temporary, error);
      throw exception_t{
        std::format("arude::config: cannot write '{}'.", temporary.string()), config_error::io_error, loc};
    }
  }
  std::filesystem::rename(temporary, target, error);
  if(error)
  {
    std::filesystem::remove(temporary, error);
    throw exception_t{std::format("arude::config: cannot replace '{}'.", target.string()), config_error::io_error, loc};
  }
}

///
///
document::document(const file_format format, const part_mode parts, std::unique_ptr<detail::backend> backend)
  : format_{format}
  , parts_{parts}
  , backend_{std::move(backend)}
{
}

///
///
auto document::require(const part_mode expected) const -> void
{
  if(parts_ == expected)
  {
    return;
  }
  throw exception_t{
    expected == part_mode::multiple
      ? "arude::config: a single-part document has no sections; call this without a section name."
      : "arude::config: a multi-part document holds sections; name the section.",
    config_error::wrong_part_mode};
}

///
///
auto document::fields(const std::string_view name) const -> std::optional<rfl::Generic>
{
  return backend_ != nullptr ? backend_->section(name) : std::nullopt;
}

///
///
auto document::fields() const -> std::optional<rfl::Generic>
{
  if(backend_ == nullptr)
  {
    return std::nullopt;
  }
  auto root = backend_->root();
  const auto* const object = std::get_if<rfl::Generic::Object>(&root.get());
  return object != nullptr && object->size() != 0 ? std::optional{std::move(root)} : std::nullopt;
}

///
///
auto document::required_version(const std::string_view name, const rfl::Generic& fields) -> std::uint32_t
{
  const auto found = stored_version(fields);
  if(!found.has_value())
  {
    throw exception_t{
      std::format("arude::config: section '{}' has no valid version.", name), config_error::invalid_version};
  }
  return *found;
}

///
///
auto document::versioned(
  const std::string_view name,
  const rfl::Generic& fields,
  const std::uint32_t version,
  const std::uint32_t known,
  const std::optional<rfl::Generic>& existing,
  const std::size_t level) -> rfl::Generic
{
  const auto* const object = std::get_if<rfl::Generic::Object>(&fields.get());
  if(object == nullptr || object->get(std::string{version_key}))
  {
    throw exception_t{
      std::format("arude::config: section '{}' must be a struct without a field named '{}'.", name, version_key),
      config_error::invalid_payload};
  }
  if(!readable_depth(fields, level))
  {
    throw exception_t{
      std::format(
        "arude::config: section '{}' nests more than {} levels deep, too deep to be read back.",
        name,
        detail::max_depth),
      config_error::invalid_payload};
  }
  if(existing.has_value())
  {
    if(const auto stored = stored_version(*existing); stored.has_value() && *stored > known)
    {
      throw exception_t{
        std::format(
          "arude::config: section '{}' has version {}, newer than {}; it is not replaced.", name, *stored, known),
        config_error::invalid_version};
    }
  }
  auto result = rfl::Generic::Object{};
  result.insert(std::string{version_key}, rfl::Generic{static_cast<std::int64_t>(version)});
  for(const auto& [key, value] : *object)
  {
    result.insert(key, value);
  }
  return result;
}

///
///
auto document::store(
  const std::string_view name, const rfl::Generic& fields, const std::uint32_t version, const std::uint32_t known)
  -> void
{
  auto& backend = writable_backend();
  backend.section(name, versioned(name, fields, version, known, backend.section(name), 1));
}

///
///
auto document::store(const rfl::Generic& fields, const std::uint32_t version, const std::uint32_t known) -> void
{
  auto& backend = writable_backend();
  backend.root(versioned(single_part_name, fields, version, known, this->fields(), 0));
}

///
///
auto document::writable_backend() -> detail::backend&
{
  if(backend_ == nullptr)
  {
    backend_ = make_backend({}, format_);
  }
  return *backend_;
}

} // namespace arude::config
