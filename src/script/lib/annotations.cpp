///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Descriptors for the parts of arude written in Lua, read from the Lua
/// Language Server annotations in their source.
///
#include "arude/script/registry.hpp"
#include "script/lib/base_library.hpp"

#include <algorithm>
#include <cctype>
#include <format>
#include <ranges>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace arude::script::detail
{
namespace
{

// What starts a line of documentation, an annotation, and a function of the
// module table.
inline constexpr auto doc_prefix = std::string_view{"---"};
inline constexpr auto annotation_prefix = std::string_view{"---@"};
inline constexpr auto function_prefix = std::string_view{"function M."};

///
/// Splits off the first word of a line, skipping blanks before it. A type is
/// read as one word, so the embedded files write a function type without
/// spaces, as in fun(super:function,...):any.
/// \param text The text, which loses the word.
/// \return The word, or nothing if only blanks were left.
///
auto take_word(std::string_view& text) -> std::string_view
{
  const auto start = text.find_first_not_of(' ');
  if(start == std::string_view::npos)
  {
    text = {};
    return {};
  }
  text.remove_prefix(start);
  const auto end = std::min(text.find(' '), text.size());
  const auto word = text.substr(0, end);
  text.remove_prefix(end);
  return word;
}

///
/// Replaces a generic type parameter by any, which is all a stub can say
/// without the parameter: "T" becomes "any", "T[]" becomes "any[]".
/// \param type The type, as annotated.
/// \param generics The function's generic parameters.
/// \return The type.
///
auto without_generics(const std::string_view type, const std::vector<std::string_view>& generics) -> std::string
{
  const auto base = type.substr(0, type.find_first_of("[?"));
  if(std::ranges::contains(generics, base))
  {
    return std::format("any{}", type.substr(base.size()));
  }
  return std::string{type};
}

///
/// What has been read about the function whose definition comes next.
///
struct pending_function final
{
  std::vector<std::string> doc;                                          // Lines of description.
  std::vector<std::string_view> generics;                                // Names from ---@generic.
  std::vector<std::pair<std::string_view, std::string_view>> parameters; // Names and types.
  std::vector<std::string_view> results;                                 // Types.
};

///
/// Reads one annotation into what is pending.
/// \param annotation The line, without "---@".
/// \param pending What is pending.
///
auto read_annotation(std::string_view annotation, pending_function& pending) -> void
{
  const auto tag = take_word(annotation);
  if(tag == "generic")
  {
    pending.generics.push_back(take_word(annotation));
  }
  else if(tag == "param")
  {
    const auto name = take_word(annotation);
    pending.parameters.emplace_back(name, take_word(annotation));
  }
  else if(tag == "return")
  {
    pending.results.push_back(take_word(annotation));
  }
}

///
/// Turns what is pending into a function's descriptor.
/// \param path The function's path.
/// \param pending What was read about it.
/// \return The descriptor.
///
auto finish(std::string path, const pending_function& pending) -> descriptor
{
  auto element = descriptor{.path = std::move(path), .kind = element_kind::function};
  for(const auto& [name, type] : pending.parameters)
  {
    // An optional parameter is annotated as "name?"; a stub spells that as an
    // optional type.
    const auto optional = name.ends_with('?');
    element.parameters.push_back(
      parameter{
        .name = std::string{optional ? name.substr(0, name.size() - 1) : name},
        .type = without_generics(type, pending.generics) + (optional ? "?" : ""),
      });
  }
  element.results =
    pending.results |
    std::views::transform(
      [&pending](const std::string_view type) -> std::string { return without_generics(type, pending.generics); }) |
    std::ranges::to<std::vector>();
  element.doc = pending.doc | std::views::join_with(' ') | std::ranges::to<std::string>();
  return element;
}

} // namespace

///
///
auto describe_lua_module(registry& bindings, const std::string_view path, const std::string_view source) -> void
{
  // The file's comment names the module first, "--- arude.table: what it
  // does.", which is the module's description.
  const auto title = std::format("{} {}: ", doc_prefix, path);
  auto& module =
    bindings.add(descriptor{.path = std::string{path}, .kind = element_kind::module}, std::source_location::current());
  auto pending = pending_function{};
  for(const auto line_range : std::views::split(source, '\n'))
  {
    // A checkout with Windows line endings embeds them too.
    auto line = std::string_view{line_range};
    if(line.ends_with('\r'))
    {
      line.remove_suffix(1);
    }
    if(module.doc.empty() && line.starts_with(title) && line.size() > title.size())
    {
      // The comment continues a sentence after the path; as a description on
      // its own it starts one.
      module.doc = line.substr(title.size());
      module.doc.front() = static_cast<char>(std::toupper(static_cast<unsigned char>(module.doc.front())));
    }
    else if(line.starts_with(annotation_prefix))
    {
      read_annotation(line.substr(annotation_prefix.size()), pending);
    }
    else if(line.starts_with(doc_prefix))
    {
      pending.doc.emplace_back(line.substr(doc_prefix.size()));
    }
    else if(line.starts_with(function_prefix))
    {
      auto name = line.substr(function_prefix.size());
      name = name.substr(0, name.find('('));
      bindings.add(finish(std::format("{}.{}", path, name), pending), std::source_location::current());
      pending = {};
    }
    else
    {
      pending = {};
    }
  }
}

} // namespace arude::script::detail
