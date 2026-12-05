///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The JSON backend, on JsonCpp. JsonCpp reads // and /* */ comments and keeps
/// them on the value they stand before, behind or after. It sorts the members
/// of every object by name, so the original order is not kept.
///
#include "arude/config/config_error.hpp"
#include "arude/config/detail/backend.hpp"

#include <json/json.h>
#include <rfl/Generic.hpp>

#include <algorithm>
#include <concepts>
#include <cstdint>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace arude::config::detail
{

namespace
{

///
///
// Recursive over the parsed value, so as deep as the file nests.
// NOLINTBEGIN(misc-no-recursion)
auto to_generic(const Json::Value& value) -> rfl::Generic
{
  switch(value.type())
  {
  case Json::booleanValue: return value.asBool();
  case Json::intValue: return static_cast<std::int64_t>(value.asInt64());
  case Json::uintValue:
    if(value.asUInt64() > static_cast<Json::UInt64>(std::numeric_limits<std::int64_t>::max()))
    {
      throw exception_t{
        std::format("arude::config: {} is too large.", value.asUInt64()), config_error::invalid_payload};
    }
    return static_cast<std::int64_t>(value.asInt64());
  case Json::realValue: return value.asDouble();
  case Json::stringValue: return value.asString();
  case Json::arrayValue:
  {
    auto array = rfl::Generic::Array{};
    for(const auto& element : value)
    {
      array.push_back(to_generic(element));
    }
    return array;
  }
  case Json::objectValue:
  {
    auto object = rfl::Generic::Object{};
    for(const auto& key : value.getMemberNames())
    {
      object.insert(key, to_generic(value[key]));
    }
    return object;
  }
  case Json::nullValue: break;
  }
  return rfl::Generic{};
}
// NOLINTEND(misc-no-recursion)

///
///
// Recursive over the section, so as deep as its type nests.
// NOLINTBEGIN(misc-no-recursion)
auto from_generic(const rfl::Generic& generic) -> Json::Value
{
  return std::visit(
    [](const auto& content) -> Json::Value
    {
      using content_t = std::remove_cvref_t<decltype(content)>;
      if constexpr(std::same_as<content_t, rfl::Generic::Object>)
      {
        auto object = Json::Value{Json::objectValue};
        for(const auto& [key, element] : content)
        {
          if(!element.is_null())
          {
            object[key] = from_generic(element);
          }
        }
        return object;
      }
      else if constexpr(std::same_as<content_t, rfl::Generic::Array>)
      {
        auto array = Json::Value{Json::arrayValue};
        for(const auto& element : content)
        {
          array.append(from_generic(element));
        }
        return array;
      }
      else if constexpr(std::same_as<content_t, std::nullopt_t>)
      {
        return Json::Value{};
      }
      else if constexpr(std::same_as<content_t, std::int64_t>)
      {
        return Json::Value{static_cast<Json::Int64>(content)};
      }
      else
      {
        return Json::Value{content};
      }
    },
    generic.get());
}
// NOLINTEND(misc-no-recursion)

///
/// Copies the comments from the old value onto the new one, recursing into
/// objects by key and arrays by index.
///
// Recursive over the new section, so as deep as its type nests.
// NOLINTBEGIN(misc-no-recursion)
auto carry(const Json::Value& old, Json::Value& fresh) -> void
{
  for(const auto placement : {Json::commentBefore, Json::commentAfterOnSameLine, Json::commentAfter})
  {
    if(old.hasComment(placement) && !fresh.hasComment(placement))
    {
      fresh.setComment(old.getComment(placement), placement);
    }
  }
  if(old.isObject() && fresh.isObject())
  {
    for(const auto& key : fresh.getMemberNames())
    {
      if(const auto* const match = old.find(key.data(), key.data() + key.size()); match != nullptr)
      {
        carry(*match, fresh[key]);
      }
    }
  }
  else if(old.isArray() && fresh.isArray())
  {
    const auto count = std::min(old.size(), fresh.size());
    for(auto index = Json::ArrayIndex{0}; index < count; ++index)
    {
      carry(old[index], fresh[index]);
    }
  }
}
// NOLINTEND(misc-no-recursion)

///
///
class json_backend final : public backend
{
public:
  ///
  /// Takes over a parsed file.
  ///
  explicit json_backend(Json::Value root);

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
  Json::Value root_;
};

///
///
json_backend::json_backend(Json::Value root)
  : root_{std::move(root)}
{
}

///
///
auto json_backend::clone() const -> std::unique_ptr<backend>
{
  return std::make_unique<json_backend>(root_);
}

///
///
auto json_backend::text_scalars() const -> bool
{
  return false;
}

///
///
auto json_backend::section(const std::string_view name) const -> std::optional<rfl::Generic>
{
  const auto* const value = root_.find(name.data(), name.data() + name.size());
  if(value == nullptr)
  {
    return std::nullopt;
  }
  if(!value->isObject())
  {
    throw exception_t{std::format("arude::config: '{}' is not a section.", name), config_error::invalid_payload};
  }
  return to_generic(*value);
}

///
///
auto json_backend::section(const std::string_view name, const rfl::Generic& fields) -> void
{
  auto fresh = from_generic(fields);
  const auto key = std::string{name};
  if(const auto* const old = root_.find(name.data(), name.data() + name.size()); old != nullptr)
  {
    carry(*old, fresh);
  }
  root_[key] = std::move(fresh);
}

///
///
auto json_backend::erase(const std::string_view name) -> bool
{
  return root_.removeMember(name.data(), name.data() + name.size(), nullptr);
}

///
///
auto json_backend::root() const -> rfl::Generic
{
  return to_generic(root_);
}

///
///
auto json_backend::root(const rfl::Generic& fields) -> void
{
  auto fresh = from_generic(fields);
  carry(root_, fresh);
  root_ = std::move(fresh);
}

///
///
auto json_backend::clear() -> bool
{
  const auto had_members = !root_.empty();
  // Clears the members only; the comments on the document stay.
  root_.clear();
  return had_members;
}

///
///
auto json_backend::render() const -> std::string
{
  auto writer = Json::StreamWriterBuilder{};
  writer["indentation"] = "  ";
  writer["emitUTF8"] = true;
  // Fifteen significant digits, so 0.1 is written as 0.1. Every number typed
  // into the file with no more digits than that reads back unchanged.
  writer["precision"] = 15;
  return Json::writeString(writer, root_) + "\n";
}

} // namespace

///
///
auto make_json_backend(const std::string_view text) -> std::unique_ptr<backend>
{
  auto root = Json::Value{Json::objectValue};
  if(text.find_first_not_of(" \t\r\n") != std::string_view::npos)
  {
    auto builder = Json::CharReaderBuilder{};
    builder["collectComments"] = true;
    builder["allowComments"] = true;
    builder["rejectDupKeys"] = true;
    // JsonCpp counts the document itself as a level, which max_depth does not.
    builder["stackLimit"] = Json::Value{static_cast<Json::UInt>(max_depth + 1)};
    const auto reader = std::unique_ptr<Json::CharReader>{builder.newCharReader()};
    auto errors = std::string{};
    auto parsed = false;
    try
    {
      parsed = reader->parse(text.data(), text.data() + text.size(), &root, &errors);
    }
    catch(const Json::Exception& error)
    {
      // JsonCpp throws, rather than reports, a document past stackLimit.
      throw exception_t{std::format("arude::config: invalid JSON: {}", error.what()), config_error::invalid_payload};
    }
    if(!parsed)
    {
      throw exception_t{std::format("arude::config: invalid JSON: {}", errors), config_error::invalid_payload};
    }
    if(!root.isObject())
    {
      throw exception_t{"arude::config: the JSON document is not an object.", config_error::invalid_payload};
    }
  }
  return std::make_unique<json_backend>(std::move(root));
}

} // namespace arude::config::detail
