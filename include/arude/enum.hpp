///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Static reflection for enumerations, re-exported from magic_enum so callers
/// write arude::enum_name rather than reaching for a second namespace.
///
/// A using-declaration rather than a using-directive: it names one entity and
/// carries its whole overload set, so this list is the interface and nothing
/// arrives merely because a future magic_enum release added it. The list is
/// also what src/arude.cppm re-exports; test/module/test_module.cpp holds the
/// two in step.
///
/// Reflection has a range. magic_enum only sees enumerators whose underlying
/// values fall in [MAGIC_ENUM_RANGE_MIN, MAGIC_ENUM_RANGE_MAX], -128 to 127 by
/// default; anything outside is invisible to every function here, and formats
/// as its integer. Widen it with a magic_enum::customize::enum_range
/// specialization for the one enum that needs it, which is a specialization of
/// magic_enum's template and so has to be written in magic_enum's namespace
/// rather than this one. Do not widen it by defining the range macros in a
/// header: a translation unit that reached magic_enum first would compile a
/// different range into the same inline entities, which is an ODR violation no
/// linker reports. If it must be global, set it as a compile definition on the
/// libarude target. magic_enum would also fail to compile an enumeration that
/// names a value just past either end, but through the formatter below that
/// reaches every enum in the program, std::filesystem::perms among them, so the
/// libarude target turns the check off with MAGIC_ENUM_NO_CHECK_OUT_OF_RANGE, a
/// PUBLIC compile definition. All of this holds even where the compiler offers
/// C++26 standard reflection, which would see every declared enumerator and
/// have no range: the target also defines
/// MAGIC_ENUM_FORCE_COMPILER_SPECIFIC_REFLECTION, so a consumer built as C++26
/// reflects the same way as libarude, built as C++23, rather than compiling
/// the same inline entities two ways.
///
/// Including this header also makes every enumeration formattable, through the
/// std::formatter that magic_enum_format.hpp declares for any enum. That is a
/// wider reach than the rest of this file: it is not confined to libarude's own
/// enumerations, nor to a consumer's, so an enum anywhere in a program that
/// includes any arude header formats as its enumerator name — and as its
/// underlying integer where the value denotes none. A type that wants something
/// else declares a full std::formatter specialization of its own, which is more
/// specialized than magic_enum's partial one and so takes precedence. Declare
/// it beside the enumeration: a translation unit that formats the type before
/// seeing the specialization instantiates magic_enum's instead, which is
/// ill-formed and goes undiagnosed. The alternative was a specialization per
/// enum, which is the same fifteen lines written again for each one and
/// forgotten for the sixteenth.
///
/// Flags are opt-in. Left to itself, magic_enum treats an enumeration whose
/// operator| and operator& are found by argument-dependent lookup as a set of
/// flags, which changes its names, count and formatting, and refuses to compile
/// one that names a value of more than one bit. Through the formatter above
/// that reaches types nobody here declared: std::chars_format is one, and
/// formatting it would stop compiling in any program that includes an arude
/// header. The libarude target therefore defines MAGIC_ENUM_NO_AUTO_IS_FLAGS as
/// a PUBLIC compile definition, so the library and its consumers agree on it,
/// as magic_enum requires of its options. An enumeration that is a set of flags
/// says so with a magic_enum::customize::enum_range specialization declaring
/// static constexpr bool is_flags = true; it then reflects its single bits and
/// a named zero, and formats a combination as their names joined by |.
///
/// The re-exports are documented by the table below rather than one block per
/// declaration, because a block there would reach nobody: magic_enum's headers
/// are not in the Doxyfile's INPUT, so doxygen cannot resolve what a
/// using-declaration names and silently drops the whole declaration. It does
/// not warn about it either, for the same reason, which is why the omission is
/// easy to miss. A file's own detailed description has no such problem, so this
/// is where the descriptions live. What libarude declares itself — enum_c and
/// enum_cast_throw — documents normally and is not repeated here.
///
/// | Name | Purpose |
/// | ---- | ------- |
/// | [case_insensitive][cast] | Predicate for the name-matching enum_cast and enum_contains. |
/// | [enum_cast][cast] | Converts an integer or a name to the value; empty if none matches or it does not fit. |
/// | [enum_contains][contains] | Whether a value, integer, or name denotes a declared enumerator. |
/// | [enum_count][count] | Number of enumerators in the enumeration. |
/// | [enum_entries][entries] | The enumerators paired with their names, by underlying value. |
/// | [enum_index][index] | Index of an enumerator within enum_values(), empty if it is not one. |
/// | [enum_integer][integer] | The underlying integer of an enumeration value. |
/// | [enum_name][name] | Name of a value, empty if it is not a declared enumerator. |
/// | [enum_names][names] | The names of the enumerators, by underlying value. |
/// | [enum_type_name][type_name] | Name of the enumeration type itself, unqualified. |
/// | [enum_value][value] | The enumerator at an index, which must be less than enum_count(). |
/// | [enum_values][values] | The enumerators, ordered by underlying value. |
/// | [bitwise_operators][bitwise] | The \|, &, ^, ~ and compound operators for flag enumerations. |
///
/// [cast]: https://github.com/Neargye/magic_enum/blob/v0.10.0/doc/reference.md#enum_cast
/// [contains]: https://github.com/Neargye/magic_enum/blob/v0.10.0/doc/reference.md#enum_contains
/// [count]: https://github.com/Neargye/magic_enum/blob/v0.10.0/doc/reference.md#enum_count
/// [entries]: https://github.com/Neargye/magic_enum/blob/v0.10.0/doc/reference.md#enum_entries
/// [index]: https://github.com/Neargye/magic_enum/blob/v0.10.0/doc/reference.md#enum_index
/// [integer]: https://github.com/Neargye/magic_enum/blob/v0.10.0/doc/reference.md#enum_integer-and-enum_underlying
/// [name]: https://github.com/Neargye/magic_enum/blob/v0.10.0/doc/reference.md#enum_name
/// [names]: https://github.com/Neargye/magic_enum/blob/v0.10.0/doc/reference.md#enum_names
/// [type_name]: https://github.com/Neargye/magic_enum/blob/v0.10.0/doc/reference.md#enum_type_name
/// [value]: https://github.com/Neargye/magic_enum/blob/v0.10.0/doc/reference.md#enum_value
/// [values]: https://github.com/Neargye/magic_enum/blob/v0.10.0/doc/reference.md#enum_values
/// [bitwise]: https://github.com/Neargye/magic_enum/blob/v0.10.0/doc/reference.md#bitwise_operators
///
/// \see https://github.com/Neargye/magic_enum/blob/v0.10.0/doc/reference.md
///
#pragma once

#include "arude/exception.hpp"

#include <magic_enum/magic_enum.hpp>
#include <magic_enum/magic_enum_bitwise.hpp>
#include <magic_enum/magic_enum_format.hpp>

#include <concepts>
#include <format>
#include <functional>
#include <source_location>
#include <string_view>
#include <type_traits>

namespace arude
{

///
/// Concept to check if a type is an enum.
/// \tparam T Type to check
///
template<typename T>
concept enum_c = std::is_enum_v<T>;

namespace detail
{

///
/// An integer argument for enum_cast_throw: any integral type but bool, which
/// is integral yet names no enumerator anyone means to look up.
/// \tparam T Type to check.
///
template<typename T>
concept enum_integer_arg_c = std::integral<T> && !std::same_as<T, bool>;

} // namespace detail

using magic_enum::case_insensitive;
using magic_enum::enum_cast;
using magic_enum::enum_contains;
using magic_enum::enum_count;
using magic_enum::enum_entries;
using magic_enum::enum_index;
using magic_enum::enum_integer;
using magic_enum::enum_name;
using magic_enum::enum_names;
using magic_enum::enum_type_name;
using magic_enum::enum_value;
using magic_enum::enum_values;

///
/// The bitwise operators for flag enumerations, re-exported from magic_enum.
/// magic_enum keeps them in a namespace of their own so that they are opt-in:
/// an enumeration that is not a flag should not silently gain a |. Bring them
/// in with a using-directive at block scope, or qualify the call, wherever a
/// flag enumeration is combined.
///
/// \see https://github.com/Neargye/magic_enum/blob/v0.10.0/doc/reference.md#bitwise_operators
///
namespace bitwise_operators
{

using magic_enum::bitwise_operators::operator&;
using magic_enum::bitwise_operators::operator&=;
using magic_enum::bitwise_operators::operator^;
using magic_enum::bitwise_operators::operator^=;
using magic_enum::bitwise_operators::operator|;
using magic_enum::bitwise_operators::operator|=;
using magic_enum::bitwise_operators::operator~;

} // namespace bitwise_operators

///
/// Converts an integer to the enumeration value, throwing if it is not one.
/// The checked counterpart of enum_cast: the same conversion, subject to the
/// same reflection range, but an unconvertible input raises instead of
/// returning an empty optional. The argument keeps its own type until enum_cast
/// has checked it, so a value that does not fit the underlying type throws
/// rather than narrowing onto some other enumerator. Use it where a failure is
/// a defect and there is nothing sensible to do with a nullopt; prefer
/// enum_cast where failure is ordinary, which is what the conventions ask of
/// exceptions.
///
/// \tparam E Enumeration to convert to.
/// \param value Underlying value of the wanted enumerator, of any integral
///        type but bool.
/// \param loc Call site carried by the exception. Defaulted; pass nothing.
/// \return The enumerator of E whose underlying value is value.
/// \throws arude::exception If value does not fit E's underlying type, if E
///         has no such enumerator, or if it has one that reflection cannot see
///         because it falls outside the range.
///
template<enum_c E>
[[nodiscard]] constexpr auto
enum_cast_throw(detail::enum_integer_arg_c auto value, std::source_location loc = std::source_location::current()) -> E;

///
/// Converts a name to the enumeration value, throwing if it is not one.
/// \see enum_cast_throw(detail::enum_integer_arg_c auto, std::source_location)
///
/// \tparam E Enumeration to convert to.
/// \tparam BinaryPredicate Character comparison, defaulting to an exact match.
/// \param value Name of the wanted enumerator, compared unqualified.
/// \param predicate Character comparison; pass case_insensitive to ignore case.
/// \param loc Call site carried by the exception. Defaulted; pass nothing.
/// \return The enumerator of E named value.
/// \throws arude::exception If E has no enumerator of that name, or has one
///         that reflection cannot see because it falls outside the range.
///
template<enum_c E, typename BinaryPredicate = std::equal_to<>>
[[nodiscard]] constexpr auto enum_cast_throw(
  std::string_view value, BinaryPredicate predicate = {}, std::source_location loc = std::source_location::current())
  -> E;

///
///
template<enum_c E>
constexpr auto enum_cast_throw(const detail::enum_integer_arg_c auto value, const std::source_location loc) -> E
{
  const auto result = enum_cast<E>(value);

  if(!result.has_value())
  {
    // exception<void> is spelled out rather than deduced: the two-argument
    // deduction guide takes the second argument as user data, so exception{msg,
    // loc} would build an exception<std::source_location> carrying the location
    // as a payload and report enum.hpp as the throw site.
    //
    // Unary plus promotes a character-like argument to int, so the message
    // shows a number rather than a glyph.
    throw exception<void>{
      std::format("arude::enum_cast_throw: {} has no enumerator with value {}", enum_type_name<E>(), +value), loc};
  }

  return result.value();
}

///
///
template<enum_c E, typename BinaryPredicate>
constexpr auto enum_cast_throw(const std::string_view value, BinaryPredicate predicate, const std::source_location loc)
  -> E
{
  const auto result = enum_cast<E>(value, predicate);

  if(!result.has_value())
  {
    throw exception<void>{
      std::format("arude::enum_cast_throw: {} has no enumerator named '{}'", enum_type_name<E>(), value), loc};
  }

  return result.value();
}

} // namespace arude
