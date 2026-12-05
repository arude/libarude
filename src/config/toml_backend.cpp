///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The TOML backend, on toml11. toml11 keeps the comments in front of and
/// behind a value attached to it, and the format of each value (hexadecimal
/// integers, inline tables, literal strings).
///
#include "arude/config/config_error.hpp"
#include "arude/config/detail/backend.hpp"
#include "arude/config/detail/codec.hpp"

#include <rfl/Generic.hpp>
#include <toml.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

// toml11 stops at max_depth only with cmake/patches/toml11-nesting-depth.patch
// applied. Without it, as when a consumer fetched toml11 first and CPM reused
// that copy, a short hostile file would overflow the stack.
#if !(defined TOML11_MAX_NESTING_DEPTH)
  #error "libarude needs toml11 with cmake/patches/toml11-nesting-depth.patch applied."
#endif // #if !(defined TOML11_MAX_NESTING_DEPTH)

namespace arude::config::detail
{

static_assert(TOML11_MAX_NESTING_DEPTH == max_depth, "toml11 must refuse a file at the depth the other formats do.");

namespace
{

///
/// toml11's ordered configuration, but for how a decimal float is read.
/// toml11 reads one through std::istringstream, which on libc++ fails for a
/// subnormal such as 5e-324, so a double the TOML backend wrote could not be
/// read back on macOS. std::from_chars reads every double exactly everywhere.
///
struct type_config : toml::ordered_type_config
{
  ///
  /// Reads a float as toml11 hands it over: its underscores, inf and nan
  /// already dealt with, an optional sign left.
  /// \param str The float's text.
  /// \param src Where it is, for the error.
  /// \param is_hex Whether it is a hexadecimal float, a toml11 extension
  ///        left to toml11.
  /// \return The value, or an error.
  ///
  static auto parse_float(const std::string& str, const toml::source_location& src, bool is_hex)
    -> toml::result<double, toml::error_info>;
};

using value_t = toml::basic_value<type_config>;

///
///
auto type_config::parse_float(const std::string& str, const toml::source_location& src, const bool is_hex)
  -> toml::result<double, toml::error_info>
{
  if(is_hex)
  {
    return toml::read_float<double>(str, src, is_hex);
  }
  // std::from_chars takes a minus sign, but no plus.
  const auto text = std::string_view{str}.starts_with('+') ? std::string_view{str}.substr(1) : std::string_view{str};
  auto number = number_from_text<double>(text);
  if(!number)
  {
    return toml::err(toml::make_error_info("toml::parse_floating: failed to read floating point value", src, "here"));
  }
  return toml::ok(*number);
}

///
///
auto is_datetime(const value_t& value) -> bool
{
  return value.is_local_date() || value.is_local_time() || value.is_local_datetime() || value.is_offset_datetime();
}

///
///
// Recursive over the parsed value, so as deep as the file nests.
// NOLINTBEGIN(misc-no-recursion)
auto to_generic(const value_t& value) -> rfl::Generic
{
  if(value.is_boolean())
  {
    return value.as_boolean();
  }
  if(value.is_integer())
  {
    return static_cast<std::int64_t>(value.as_integer());
  }
  if(value.is_floating())
  {
    return static_cast<double>(value.as_floating());
  }
  if(value.is_string())
  {
    return value.as_string();
  }
  if(is_datetime(value))
  {
    // As text, which reflect-cpp reads into a std::string or an rfl::Timestamp.
    // carry() turns it back into a date when the section is written.
    return toml::format(value);
  }
  if(value.is_array())
  {
    auto array = rfl::Generic::Array{};
    for(const auto& element : value.as_array())
    {
      array.push_back(to_generic(element));
    }
    return array;
  }
  if(value.is_table())
  {
    auto object = rfl::Generic::Object{};
    for(const auto& [key, element] : value.as_table())
    {
      object.insert(key, to_generic(element));
    }
    return object;
  }
  return rfl::Generic{};
}
// NOLINTEND(misc-no-recursion)

///
/// \param number A floating point value.
/// \return The value, written with as many significant digits as it takes to
///         read back as the same double. toml11 writes six unless told
///         otherwise, which turned 123456.789 into 123457.0.
///
auto floating_value(const double number) -> value_t
{
  auto value = value_t{number};
  if(!std::isfinite(number))
  {
    return value;
  }
  // std::to_chars writes the shortest text that reads back as the same
  // double; its significant digits are the precision to ask toml11 for.
  auto buffer = std::array<char, 32>{};
  auto* const end = std::to_chars(buffer.data(), buffer.data() + buffer.size(), number).ptr;
  auto digits = std::size_t{0};
  for(const auto c : std::string_view{buffer.data(), end})
  {
    if(c == 'e')
    {
      break;
    }
    if((c >= '1' && c <= '9') || (c == '0' && digits > 0))
    {
      ++digits;
    }
  }
  value.as_floating_fmt().prec = std::max(digits, std::size_t{1});
  return value;
}

///
/// \return The value, or nothing for null, which TOML cannot hold.
///
// Recursive over the section, so as deep as its type nests.
// NOLINTBEGIN(misc-no-recursion)
auto from_generic(const rfl::Generic& generic) -> std::optional<value_t>
{
  return std::visit(
    [](const auto& content) -> std::optional<value_t>
    {
      using content_t = std::remove_cvref_t<decltype(content)>;
      if constexpr(std::same_as<content_t, rfl::Generic::Object>)
      {
        auto table = value_t{value_t::table_type{}};
        for(const auto& [key, element] : content)
        {
          if(auto converted = from_generic(element); converted.has_value())
          {
            table.as_table().emplace(key, std::move(*converted));
          }
        }
        return table;
      }
      else if constexpr(std::same_as<content_t, rfl::Generic::Array>)
      {
        auto array = value_t{value_t::array_type{}};
        for(const auto& element : content)
        {
          // Left out, the element would shift every one after it.
          auto converted = from_generic(element);
          if(!converted.has_value())
          {
            throw exception_t{
              "arude::config: TOML cannot hold an empty element of an array.", config_error::invalid_payload};
          }
          array.as_array().push_back(std::move(*converted));
        }
        const auto& elements = array.as_array();
        if(!elements.empty() && std::ranges::all_of(elements, [](const value_t& e) -> bool { return e.is_table(); }))
        {
          array.as_array_fmt().fmt = toml::array_format::array_of_tables;
        }
        return array;
      }
      else if constexpr(std::same_as<content_t, std::nullopt_t>)
      {
        return std::nullopt;
      }
      else if constexpr(std::same_as<content_t, double>)
      {
        return floating_value(content);
      }
      else
      {
        return value_t{content};
      }
    },
    generic.get());
}
// NOLINTEND(misc-no-recursion)

///
/// \return Whether both are the same scalar, so the old one, with its comments
///         and its exact spelling, can stay.
///
auto same_scalar(const value_t& old, const value_t& fresh) -> bool
{
  if(old.type() != fresh.type())
  {
    return false;
  }
  if(old.is_boolean())
  {
    return old.as_boolean() == fresh.as_boolean();
  }
  if(old.is_integer())
  {
    return old.as_integer() == fresh.as_integer();
  }
  if(old.is_floating())
  {
    return old.as_floating() == fresh.as_floating();
  }
  if(old.is_string())
  {
    return old.as_string() == fresh.as_string();
  }
  return false;
}

///
/// \return text parsed as a TOML value of the same kind as like, if it is one.
///
auto reparse_like(const value_t& like, const std::string& text) -> std::optional<value_t>
{
  auto parsed = toml::try_parse_str<type_config>("v = " + text);
  if(parsed.is_err() || !parsed.unwrap().contains("v"))
  {
    return std::nullopt;
  }
  auto value = parsed.unwrap().at("v");
  if(value.type() != like.type())
  {
    return std::nullopt;
  }
  return value;
}

///
/// Copies the comments, and where the type allows the format, from the old
/// value onto the new one, recursing into tables by key and arrays by index.
///
// Recursive over the new section, so as deep as its type nests.
// NOLINTBEGIN(misc-no-recursion)
auto carry(const value_t& old, value_t& fresh) -> void
{
  if(same_scalar(old, fresh))
  {
    fresh = old;
    return;
  }
  if(is_datetime(old) && fresh.is_string())
  {
    if(auto date = reparse_like(old, fresh.as_string()); date.has_value())
    {
      fresh = std::move(*date);
    }
  }
  fresh.comments() = old.comments();
  if(old.is_table() && fresh.is_table())
  {
    fresh.as_table_fmt() = old.as_table_fmt();
    for(auto& [key, element] : fresh.as_table())
    {
      if(old.contains(key))
      {
        carry(old.at(key), element);
      }
    }
  }
  else if(old.is_array() && fresh.is_array())
  {
    const auto old_tables = old.as_array_fmt().fmt == toml::array_format::array_of_tables;
    const auto new_tables = fresh.as_array_fmt().fmt == toml::array_format::array_of_tables;
    if(old_tables == new_tables)
    {
      fresh.as_array_fmt() = old.as_array_fmt();
    }
    const auto count = std::min(old.as_array().size(), fresh.as_array().size());
    for(auto index = std::size_t{0}; index < count; ++index)
    {
      carry(old.as_array().at(index), fresh.as_array().at(index));
    }
  }
  else if(old.is_integer() &&
          fresh.is_integer() &&
          (old.as_integer_fmt().fmt == toml::integer_format::dec || fresh.as_integer() >= 0))
  {
    // Only a decimal format carries over to a negative number: TOML has no
    // hexadecimal, octal or binary spelling for one.
    fresh.as_integer_fmt() = old.as_integer_fmt();
  }
}
// NOLINTEND(misc-no-recursion)

///
///
class toml_backend final : public backend
{
public:
  ///
  /// Takes over a parsed file.
  ///
  explicit toml_backend(value_t root);

  [[nodiscard]] auto clone() const -> std::unique_ptr<backend> override;
  [[nodiscard]] auto text_scalars() const -> bool override;
  [[nodiscard]] auto section(std::string_view name) const -> std::optional<rfl::Generic> override;
  auto section(std::string_view name, const rfl::Generic& fields) -> void override;
  auto erase(std::string_view name) -> bool override;
  [[nodiscard]] auto root() const -> rfl::Generic override;
  auto root(const rfl::Generic& fields) -> void override;
  auto clear() -> bool override;
  [[nodiscard]] auto render() const -> std::string override;

private:
  value_t root_;
};

///
///
toml_backend::toml_backend(value_t root)
  : root_{std::move(root)}
{
}

///
///
auto toml_backend::clone() const -> std::unique_ptr<backend>
{
  return std::make_unique<toml_backend>(root_);
}

///
///
auto toml_backend::text_scalars() const -> bool
{
  return false;
}

///
///
auto toml_backend::section(const std::string_view name) const -> std::optional<rfl::Generic>
{
  const auto key = std::string{name};
  if(!root_.contains(key))
  {
    return std::nullopt;
  }
  const auto& value = root_.at(key);
  if(!value.is_table())
  {
    throw exception_t{std::format("arude::config: '{}' is not a section.", name), config_error::invalid_payload};
  }
  return to_generic(value);
}

///
///
auto toml_backend::section(const std::string_view name, const rfl::Generic& fields) -> void
{
  auto fresh = from_generic(fields).value_or(value_t{value_t::table_type{}});
  const auto key = std::string{name};
  auto& table = root_.as_table();
  if(const auto existing = table.find(key); existing != table.end())
  {
    carry(existing->second, fresh);
    existing->second = std::move(fresh);
  }
  else
  {
    table.emplace(key, std::move(fresh));
  }
}

///
///
auto toml_backend::erase(const std::string_view name) -> bool
{
  return root_.as_table().erase(std::string{name}) != 0;
}

///
///
auto toml_backend::root() const -> rfl::Generic
{
  return to_generic(root_);
}

///
///
auto toml_backend::root(const rfl::Generic& fields) -> void
{
  auto fresh = from_generic(fields).value_or(value_t{value_t::table_type{}});
  carry(root_, fresh);
  root_ = std::move(fresh);
}

///
///
auto toml_backend::clear() -> bool
{
  auto& table = root_.as_table();
  const auto had_entries = !table.empty();
  table.clear();
  return had_entries;
}

///
///
auto toml_backend::render() const -> std::string
{
  return toml::format(root_);
}

} // namespace

///
///
auto make_toml_backend(const std::string_view text) -> std::unique_ptr<backend>
{
  try
  {
    return std::make_unique<toml_backend>(toml::parse_str<type_config>(std::string{text}));
  }
  catch(const toml::syntax_error& error)
  {
    throw exception_t{std::format("arude::config: invalid TOML: {}", error.what()), config_error::invalid_payload};
  }
}

} // namespace arude::config::detail
