///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Conversion between sections and rfl::Generic: generic_reader, decode(), and
/// read_section(), which walks the upgrade chain.
///
#pragma once

#include "arude/config/config_error.hpp"
#include "arude/config/section.hpp"

#include <rfl/always_false.hpp>
#include <rfl/Generic.hpp>
#include <rfl/generic/Reader.hpp>
#include <rfl/generic/Writer.hpp>
#include <rfl/parsing/Parser.hpp>
#include <rfl/Processors.hpp>
#include <rfl/Result.hpp>

#include <cctype>
#include <charconv>
#include <concepts>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <variant>

namespace arude::config::detail
{

///
/// Parses a number from text, ignoring surrounding white space.
/// \tparam T The arithmetic type to parse.
/// \param text The text, as an XML element holds it.
/// \return The number, or an error naming the text.
///
template<typename T>
[[nodiscard]] auto number_from_text(std::string_view text) -> rfl::Result<T>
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
  auto number = T{};
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
  if(error != std::errc{} || end != text.data() + text.size())
  {
    return rfl::error(std::format("'{}' is not a number that fits this field.", text));
  }
  return number;
}

///
/// Reads a boolean from a scalar.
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
  if(*text == "true")
  {
    return true;
  }
  if(*text == "false")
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
/// and empty text is accepted as an empty object or array.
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
  /// \return The array, or an empty one for empty text with text_scalars.
  ///
  [[nodiscard]] auto to_array(const InputVarType& var) const noexcept -> rfl::Result<InputArrayType>;

  ///
  /// \param var The value.
  /// \return The object, or an empty one for empty text with text_scalars.
  ///
  [[nodiscard]] auto to_object(const InputVarType& var) const noexcept -> rfl::Result<InputObjectType>;

  ///
  /// Whether every scalar is stored as text; see backend::text_scalars().
  ///
  bool text_scalars = false;
};

///
///
template<class T>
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
  if(const auto* const text = std::get_if<std::string>(&var.get()); text_scalars && text != nullptr && text->empty())
  {
    return InputArrayType{};
  }
  return var.to_array();
}

///
///
inline auto generic_reader::to_object(const InputVarType& var) const noexcept -> rfl::Result<InputObjectType>
{
  if(const auto* const text = std::get_if<std::string>(&var.get()); text_scalars && text != nullptr && text->empty())
  {
    return InputObjectType{};
  }
  return var.to_object();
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

} // namespace arude::config::detail
