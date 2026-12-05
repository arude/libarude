///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Conversion between sections and rfl::Generic: generic_reader, decode(), and
/// read_section(), which walks the upgrade chain, one way; generic_writer and
/// encode() the other.
///
#pragma once

#include "arude/config/config_error.hpp"
#include "arude/config/section.hpp"

#include <rfl/always_false.hpp>
#include <rfl/Generic.hpp>
#include <rfl/generic/Reader.hpp>
#include <rfl/generic/Writer.hpp>
#include <rfl/parsing/Parent.hpp>
#include <rfl/parsing/Parser.hpp>
#include <rfl/Processors.hpp>
#include <rfl/Result.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <concepts>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <variant>

namespace arude::config::detail
{

///
/// \param text Any text.
/// \return Whether it is empty or white space only, as the text of an XML
///         element written as an empty pair of tags on two lines is.
///
[[nodiscard]] inline auto is_blank(const std::string_view text) -> bool
{
  return std::ranges::all_of(
    text, [](const char c) -> bool { return std::isspace(static_cast<unsigned char>(c)) != 0; });
}

///
/// \param text Any text.
/// \return text without the white space at either end, which XML keeps
///         around a value written on lines of its own.
///
[[nodiscard]] inline auto trimmed(std::string_view text) -> std::string_view
{
  const auto is_space = [](const char c) -> bool { return std::isspace(static_cast<unsigned char>(c)) != 0; };
  while(!text.empty() && is_space(text.front()))
  {
    text.remove_prefix(1);
  }
  while(!text.empty() && is_space(text.back()))
  {
    text.remove_suffix(1);
  }
  return text;
}

///
/// Parses a number from text, ignoring surrounding white space.
/// \tparam T The arithmetic type to parse.
/// \param padded The text, as an XML element holds it.
/// \return The number, or an error naming the text.
///
template<typename T>
[[nodiscard]] auto number_from_text(const std::string_view padded) -> rfl::Result<T>
{
  const auto text = trimmed(padded);
  auto number = T{};
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
  if(error != std::errc{} || end != text.data() + text.size())
  {
    return rfl::error(std::format("'{}' is not a number that fits this field.", text));
  }
  return number;
}

///
/// Reads a boolean from a scalar, ignoring white space around text.
/// \param var The scalar.
/// \param text The scalar's text where the format stores every scalar as text,
///        or null.
/// \return The boolean, or an error.
///
[[nodiscard]] inline auto bool_from_generic(const rfl::Generic& var, const std::string* const text) -> rfl::Result<bool>
{
  if(text == nullptr)
  {
    return var.to_bool();
  }
  if(trimmed(*text) == "true")
  {
    return true;
  }
  if(trimmed(*text) == "false")
  {
    return false;
  }
  return rfl::error(std::format("'{}' is not a boolean.", *text));
}

///
/// Reads a floating point number from a scalar, accepting an integer.
/// \tparam T The floating point type.
/// \param var The scalar.
/// \param text As bool_from_generic() takes it.
/// \return The number, or an error.
///
template<std::floating_point T>
[[nodiscard]] auto floating_from_generic(const rfl::Generic& var, const std::string* const text) -> rfl::Result<T>
{
  if(const auto* const number = std::get_if<double>(&var.get()))
  {
    return static_cast<T>(*number);
  }
  if(const auto* const number = std::get_if<std::int64_t>(&var.get()))
  {
    return static_cast<T>(*number);
  }
  if(text != nullptr)
  {
    return number_from_text<T>(*text);
  }
  return rfl::error("Expected a floating point number.");
}

///
/// Reads an integer from a scalar, refusing one that does not fit T.
/// \tparam T The integral type.
/// \param var The scalar.
/// \param text As bool_from_generic() takes it.
/// \return The number, or an error.
///
template<std::integral T>
[[nodiscard]] auto integer_from_generic(const rfl::Generic& var, const std::string* const text) -> rfl::Result<T>
{
  if(text != nullptr)
  {
    return number_from_text<T>(*text);
  }
  const auto* const number = std::get_if<std::int64_t>(&var.get());
  if(number == nullptr)
  {
    return rfl::error("Expected an integer.");
  }
  if(!std::in_range<T>(*number))
  {
    return rfl::error(std::format("{} does not fit this field.", *number));
  }
  return static_cast<T>(*number);
}

///
/// Reads an rfl::Generic like rfl::generic::Reader, with two differences.
/// Integers are range checked; the base class would truncate 70000 into a
/// std::uint16_t without a word. And with text_scalars set, for formats that
/// store every value as text, numbers and booleans are parsed from the text,
/// and blank text is accepted as an empty object or array.
///
/// The member names are the ones reflect-cpp's parser calls, and hide the
/// base class's.
///
struct generic_reader : rfl::generic::Reader
{
  ///
  /// Converts a scalar to the type of the field it is read into.
  /// \tparam T The field's type.
  /// \param var The scalar.
  /// \return The value, or an error.
  ///
  template<class T>
  [[nodiscard]] auto to_basic_type(const InputVarType& var) const noexcept -> rfl::Result<T>;

  ///
  /// \param var The value.
  /// \return The array, or an empty one for blank text with text_scalars.
  ///
  // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): hiding the base's is the point; see above.
  [[nodiscard]] auto to_array(const InputVarType& var) const noexcept -> rfl::Result<InputArrayType>;

  ///
  /// \param var The value.
  /// \return The object, or an empty one for blank text with text_scalars.
  ///
  // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): hiding the base's is the point; see above.
  [[nodiscard]] auto to_object(const InputVarType& var) const noexcept -> rfl::Result<InputObjectType>;

  ///
  /// Whether every scalar is stored as text; see backend::text_scalars().
  ///
  bool text_scalars = false;
};

///
///
template<class T>
// The only throw the check finds is std::format_error, from number_from_text()'s std::format; its format string
// is checked at compile time, so that cannot happen. bad_alloc ends in std::terminate, as for any noexcept.
// NOLINTNEXTLINE(bugprone-exception-escape)
auto generic_reader::to_basic_type(const InputVarType& var) const noexcept -> rfl::Result<T>
{
  using value_t = std::remove_cvref_t<T>;
  const auto* const text = text_scalars ? std::get_if<std::string>(&var.get()) : nullptr;
  if constexpr(std::same_as<value_t, std::string>)
  {
    return var.to_string();
  }
  else if constexpr(std::same_as<value_t, bool>)
  {
    return bool_from_generic(var, text);
  }
  else if constexpr(std::floating_point<value_t>)
  {
    return floating_from_generic<value_t>(var, text);
  }
  else if constexpr(std::integral<value_t>)
  {
    return integer_from_generic<value_t>(var, text);
  }
  else
  {
    static_assert(rfl::always_false_v<T>, "Unsupported type.");
  }
}

///
///
inline auto generic_reader::to_array(const InputVarType& var) const noexcept -> rfl::Result<InputArrayType>
{
  if(const auto* const text = std::get_if<std::string>(&var.get()); text_scalars && text != nullptr && is_blank(*text))
  {
    return InputArrayType{};
  }
  return var.to_array();
}

///
///
inline auto generic_reader::to_object(const InputVarType& var) const noexcept -> rfl::Result<InputObjectType>
{
  if(const auto* const text = std::get_if<std::string>(&var.get()); text_scalars && text != nullptr && is_blank(*text))
  {
    return InputObjectType{};
  }
  return var.to_object();
}

///
/// Writes an rfl::Generic like rfl::generic::Writer, but notes an unsigned
/// value too large for the std::int64_t the base class casts every integer to.
/// The base class would write std::uint64_t's largest value as -1, which
/// reads back as an error at best.
///
/// The member names are the ones reflect-cpp's parser calls, and hide the
/// base class's. They are noexcept there, so they note the value rather than
/// throw; encode() throws for them.
///
struct generic_writer : rfl::generic::Writer
{
  ///
  /// Adds a scalar to an array.
  /// \tparam T The scalar's type.
  /// \param var The scalar.
  /// \param parent The array.
  /// \return The scalar as written.
  ///
  template<class T>
  auto add_value_to_array(const T& var, OutputArrayType* parent) const noexcept -> OutputVarType;

  ///
  /// Adds a scalar to an object.
  /// \tparam T The scalar's type.
  /// \param name The field's name.
  /// \param var The scalar.
  /// \param parent The object.
  /// \return The scalar as written.
  ///
  template<class T>
  auto add_value_to_object(const std::string_view& name, const T& var, OutputObjectType* parent) const noexcept
    -> OutputVarType;

  ///
  /// Writes a scalar as the whole value.
  /// \tparam T The scalar's type.
  /// \param var The scalar.
  /// \return The scalar as written.
  ///
  template<class T>
  auto value_as_root(const T& var) const noexcept -> OutputVarType;

  ///
  /// Notes var if it does not fit a std::int64_t.
  /// \tparam T The scalar's type.
  /// \param var The scalar.
  /// \param name Where it is: a field's name, which outlives the writer, or
  ///        empty for an array element.
  ///
  template<class T>
  auto check(const T& var, std::string_view name) const noexcept -> void;

  ///
  /// The first value too large to write, if there was one.
  ///
  mutable std::optional<std::uint64_t> too_large;

  ///
  /// The field too_large was in, or empty for an array element.
  ///
  mutable std::string_view too_large_name;
};

///
///
template<class T>
auto generic_writer::add_value_to_array(const T& var, OutputArrayType* const parent) const noexcept -> OutputVarType
{
  check(var, {});
  return rfl::generic::Writer::add_value_to_array(var, parent);
}

///
///
template<class T>
auto generic_writer::add_value_to_object(
  const std::string_view& name, const T& var, OutputObjectType* const parent) const noexcept -> OutputVarType
{
  check(var, name);
  return rfl::generic::Writer::add_value_to_object(name, var, parent);
}

///
///
template<class T>
auto generic_writer::value_as_root(const T& var) const noexcept -> OutputVarType
{
  check(var, {});
  return rfl::generic::Writer::value_as_root(var);
}

///
///
template<class T>
auto generic_writer::check(const T& var, const std::string_view name) const noexcept -> void
{
  if constexpr(std::unsigned_integral<T> && !std::same_as<T, bool>)
  {
    if(!too_large.has_value() && !std::in_range<std::int64_t>(var))
    {
      too_large = var;
      too_large_name = name;
    }
  }
}

///
/// Converts a section to the rfl::Generic a backend writes.
/// \tparam T The section type.
/// \param value The section.
/// \param name The section's name, for the error message.
/// \return The section's fields.
/// \throws arude::config::exception_t With invalid_payload if an unsigned
///         field holds a value larger than the largest std::int64_t, which no
///         format here can hold.
///
template<section_c T>
[[nodiscard]] auto encode(const T& value, const std::string_view name) -> rfl::Generic
{
  auto writer = generic_writer{};
  rfl::parsing::Parser<generic_reader, generic_writer, T, rfl::Processors<>>::write(
    writer, value, rfl::parsing::Parent<generic_writer>::Root{});
  if(writer.too_large.has_value())
  {
    const auto field =
      writer.too_large_name.empty() ? std::string{} : std::format(" in field '{}'", writer.too_large_name);
    throw exception_t{
      std::format(
        "arude::config: section '{}': {}{} is larger than {}, the largest value a "
        "section can hold.",
        name,
        *writer.too_large,
        field,
        std::numeric_limits<std::int64_t>::max()),
      config_error::invalid_payload};
  }
  return std::move(writer.root());
}

///
/// Reads T from the fields of a section, without looking at its version.
/// \tparam T The section type.
/// \param fields The section's fields.
/// \param text_scalars Whether every scalar is stored as text.
/// \return The section, or an error.
///
template<class T>
[[nodiscard]] auto decode(const rfl::Generic& fields, const bool text_scalars) -> rfl::Result<T>
{
  auto reader = generic_reader{};
  reader.text_scalars = text_scalars;
  return rfl::parsing::Parser<generic_reader, rfl::generic::Writer, T, rfl::Processors<>>::read(reader, fields);
}

///
/// Reads T from a section stored at version found, upgrading through
/// T::previous_t as far back as needed.
///
/// \tparam T The section type.
/// \param fields The section's fields.
/// \param found The version the section is stored at.
/// \param text_scalars Whether every scalar is stored as text.
/// \param name The section's name, for the error message.
/// \return The section, as T.
/// \throws arude::config::exception_t If found is newer than T, older than the
///         upgrade chain reaches, or the fields do not hold the type.
///
template<section_c T>
[[nodiscard]] auto read_section(
  const rfl::Generic& fields, const std::uint32_t found, const bool text_scalars, const std::string_view name) -> T
{
  // Without this, a type that means to be upgradable and gets upgrade()'s
  // signature or the versions wrong is read as one that is not, and the
  // mistake shows only when an older file is met, as invalid_version.
  if constexpr(requires { typename T::previous_t; })
  {
    static_assert(
      upgradable_c<T>,
      "A section that names previous_t must be upgradable_c: previous_t is a section_c with a lower "
      "version, and T has static auto upgrade(const previous_t&) -> T.");
  }
  if(found == T::version)
  {
    auto result = decode<T>(fields, text_scalars);
    if(!result)
    {
      throw exception_t{
        std::format("arude::config: section '{}', version {}: {}", name, found, result.error().what()),
        config_error::invalid_payload};
    }
    return std::move(result).value();
  }
  if constexpr(upgradable_c<T>)
  {
    if(found < T::version)
    {
      return T::upgrade(read_section<typename T::previous_t>(fields, found, text_scalars, name));
    }
  }
  throw exception_t{
    std::format(
      "arude::config: section '{}' has version {}, which cannot be read as version {}.", name, found, T::version),
    config_error::invalid_version};
}

///
/// Converts a section down its chain to Target, one downgrade() at a time:
/// the counterpart of read_section(), for writing.
///
/// \tparam Target The type to convert to: the section's own, or one before it.
/// \param value The section to convert.
/// \return value as Target.
///
template<section_c Target>
[[nodiscard]] auto downgrade_section(const downgradable_to_c<Target> auto& value) -> Target
{
  using source_t = std::remove_cvref_t<decltype(value)>;
  if constexpr(std::same_as<source_t, Target>)
  {
    return value;
  }
  else
  {
    return downgrade_section<Target>(source_t::downgrade(value));
  }
}

} // namespace arude::config::detail
