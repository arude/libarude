///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The XML backend, on pugixml. Comments are nodes of their own here, so they
/// are kept by copying each one to the same place in the new section.
///
/// Mapping: every section is a child element of the root element, every field
/// a child element of its section, every scalar the text of its element. An
/// array is an element whose children are all named "item"; an empty array, an
/// empty object and an empty string are all an empty element, told apart by the
/// field they are read into, and an element holding white space alone is an
/// empty array or object too. Attributes are ignored.
///
#include "arude/config/config_error.hpp"
#include "arude/config/detail/backend.hpp"
#include "arude/config/detail/codec.hpp"

#include <pugixml.hpp>
#include <rfl/Generic.hpp>

#include <algorithm>
#include <cctype>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace arude::config::detail
{

namespace
{

// Null-terminated, because pugixml takes names as C strings.
inline constexpr auto item_name = "item";
inline constexpr auto root_name = "config";

///
///
auto is_element(const pugi::xml_node node) -> bool
{
  return node.type() == pugi::node_element;
}

///
///
// Recursive over the parsed value, so as deep as the file nests.
// NOLINTBEGIN(misc-no-recursion)
auto to_generic(const pugi::xml_node node) -> rfl::Generic
{
  auto children = std::vector<pugi::xml_node>{};
  for(const auto child : node.children())
  {
    if(is_element(child))
    {
      children.push_back(child);
    }
  }
  if(children.empty())
  {
    return std::string{node.text().get()};
  }
  if(std::ranges::all_of(
       children, [](const pugi::xml_node child) -> bool { return std::string_view{child.name()} == item_name; }))
  {
    auto array = rfl::Generic::Array{};
    for(const auto child : children)
    {
      array.push_back(to_generic(child));
    }
    return array;
  }
  auto object = rfl::Generic::Object{};
  for(const auto child : children)
  {
    object.insert(std::string{child.name()}, to_generic(child));
  }
  return object;
}
// NOLINTEND(misc-no-recursion)

///
/// \throws arude::config::exception_t If name cannot be an XML element name.
///
auto check_name(const std::string_view name) -> void
{
  const auto is_start = [](const char c) -> bool
  { return std::isalpha(static_cast<unsigned char>(c)) != 0 || c == '_'; };
  const auto is_rest = [&is_start](const char c) -> bool
  { return is_start(c) || std::isdigit(static_cast<unsigned char>(c)) != 0 || c == '-' || c == '.'; };
  if(name.empty() || !is_start(name.front()) || !std::ranges::all_of(name, is_rest))
  {
    throw exception_t{
      std::format("arude::config: '{}' is not a valid XML element name.", name), config_error::invalid_payload};
  }
}

///
/// Sets the text of an empty element to a scalar; null leaves it empty.
///
auto set_scalar(pugi::xml_node element, const auto& content) -> void
{
  using content_t = std::remove_cvref_t<decltype(content)>;
  if constexpr(std::same_as<content_t, std::string>)
  {
    if(!content.empty())
    {
      element.text().set(content.c_str());
    }
  }
  else if constexpr(std::same_as<content_t, bool>)
  {
    element.text().set(content ? "true" : "false");
  }
  else if constexpr(std::same_as<content_t, std::int64_t> || std::same_as<content_t, double>)
  {
    // std::format writes the shortest text that reads back as the same number.
    element.text().set(std::format("{}", content).c_str());
  }
}

///
/// Fills an empty element with the content of generic.
///
// Recursive over the section, so as deep as its type nests.
// NOLINTBEGIN(misc-no-recursion)
auto fill(pugi::xml_node element, const rfl::Generic& generic) -> void
{
  std::visit(
    [&element](const auto& content) -> void
    {
      using content_t = std::remove_cvref_t<decltype(content)>;
      if constexpr(std::same_as<content_t, rfl::Generic::Object>)
      {
        // Read back, an element whose children are all items is an array.
        if(content.size() == 1 && content.begin()->first == item_name)
        {
          throw exception_t{
            std::format(
              "arude::config: XML cannot tell an object whose only field is '{}' from an "
              "array.",
              item_name),
            config_error::invalid_payload};
        }
        for(const auto& [key, value] : content)
        {
          if(!value.is_null())
          {
            check_name(key);
            fill(element.append_child(key.c_str()), value);
          }
        }
      }
      else if constexpr(std::same_as<content_t, rfl::Generic::Array>)
      {
        for(const auto& value : content)
        {
          // An empty item is an empty string, object or array, so it cannot
          // also stand for nothing.
          if(value.is_null())
          {
            throw exception_t{
              "arude::config: XML cannot hold an empty element of an array.", config_error::invalid_payload};
          }
          fill(element.append_child(item_name), value);
        }
      }
      else
      {
        set_scalar(element, content);
      }
    },
    generic.get());
}
// NOLINTEND(misc-no-recursion)

///
/// \return The index-th child element of parent named name, or an empty node.
///
auto nth_child(const pugi::xml_node parent, const char* const name, const std::size_t index) -> pugi::xml_node
{
  auto count = std::size_t{0};
  for(const auto child : parent.children(name))
  {
    if(count == index)
    {
      return child;
    }
    ++count;
  }
  return {};
}

///
/// \return How many earlier siblings of node share its name.
///
auto occurrence(const pugi::xml_node node) -> std::size_t
{
  auto count = std::size_t{0};
  for(auto sibling = node.previous_sibling(node.name()); !sibling.empty();
      sibling = sibling.previous_sibling(node.name()))
  {
    ++count;
  }
  return count;
}

///
/// Copies the comments of the old element to the same places in the new one:
/// those in front of a child to the matching child, matched by name and
/// position among same-named siblings, and those behind the last child to the
/// end. Recurses into matching children.
///
// Recursive over the new section, so as deep as its type nests.
// NOLINTBEGIN(misc-no-recursion)
auto carry(const pugi::xml_node old, pugi::xml_node fresh) -> void
{
  for(auto child = fresh.first_child(); !child.empty(); child = child.next_sibling())
  {
    if(!is_element(child))
    {
      continue;
    }
    const auto match = nth_child(old, child.name(), occurrence(child));
    if(!match)
    {
      continue;
    }
    auto comments = std::vector<pugi::xml_node>{};
    for(auto before = match.previous_sibling(); !before.empty() && before.type() == pugi::node_comment;
        before = before.previous_sibling())
    {
      comments.push_back(before);
    }
    for(const auto comment : comments | std::views::reverse)
    {
      fresh.insert_copy_before(comment, child);
    }
    carry(match, child);
  }
  auto trailing = std::vector<pugi::xml_node>{};
  for(auto after = old.last_child(); !after.empty() && !is_element(after); after = after.previous_sibling())
  {
    if(after.type() == pugi::node_comment)
    {
      trailing.push_back(after);
    }
  }
  for(const auto comment : trailing | std::views::reverse)
  {
    fresh.append_copy(comment);
  }
}
// NOLINTEND(misc-no-recursion)

///
/// Looks for an element deeper than max_depth, a child of the root element
/// being at level 1. A walker, because pugixml walks the tree without
/// recursing, and the point is not to recurse as deep as the file nests.
///
class depth_check final : public pugi::xml_tree_walker
{
public:
  ///
  /// Stops the walk at the first element too deep.
  ///
  auto for_each(pugi::xml_node& node) -> bool override;

  ///
  /// \return Whether the walk found an element too deep.
  ///
  [[nodiscard]] auto too_deep() const -> bool;

private:
  bool too_deep_ = false;
};

///
///
auto depth_check::for_each(pugi::xml_node& node) -> bool
{
  // The walk starts at the document, so the root element is at depth 0.
  too_deep_ = is_element(node) && std::cmp_greater(depth(), max_depth);
  return !too_deep_;
}

///
///
auto depth_check::too_deep() const -> bool
{
  return too_deep_;
}

///
/// Collects pugixml's output in a string.
///
class string_writer final : public pugi::xml_writer
{
public:
  ///
  /// Appends size bytes from data.
  ///
  auto write(const void* data, std::size_t size) -> void override;

  ///
  /// \return Everything written so far.
  ///
  [[nodiscard]] auto text() && -> std::string;

private:
  std::string text_;
};

///
///
auto string_writer::write(const void* const data, const std::size_t size) -> void
{
  text_.append(static_cast<const char*>(data), size);
}

///
///
auto string_writer::text() && -> std::string
{
  return std::move(text_);
}

///
///
class xml_backend final : public backend
{
public:
  ///
  /// Parses text, or starts a new document if it is empty.
  ///
  explicit xml_backend(std::string_view text);

  ///
  /// Copies another document.
  ///
  xml_backend(const xml_backend& other);

  xml_backend(xml_backend&&) = delete;
  ~xml_backend() override = default;
  auto operator=(const xml_backend&) -> xml_backend& = delete;
  auto operator=(xml_backend&&) -> xml_backend& = delete;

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
  ///
  /// \return The root element, which holds the sections.
  ///
  [[nodiscard]] auto root_element() const -> pugi::xml_node;

  pugi::xml_document document_;
};

///
///
xml_backend::xml_backend(const std::string_view text)
{
  if(text.find_first_not_of(" \t\r\n") == std::string_view::npos)
  {
    auto declaration = document_.append_child(pugi::node_declaration);
    declaration.append_attribute("version").set_value("1.0");
    declaration.append_attribute("encoding").set_value("UTF-8");
    document_.append_child(root_name);
    return;
  }
  const auto result = document_.load_buffer(text.data(), text.size(), pugi::parse_full | pugi::parse_ws_pcdata_single);
  if(!result)
  {
    throw exception_t{
      std::format("arude::config: invalid XML at offset {}: {}", result.offset, result.description()),
      config_error::invalid_payload};
  }
  // Reading a section converts it recursively, so a file too deep for that
  // is refused whole, as TOML and JSON refuse one.
  auto check = depth_check{};
  document_.traverse(check);
  if(check.too_deep())
  {
    throw exception_t{
      std::format("arude::config: invalid XML: nested more than {} levels deep.", max_depth),
      config_error::invalid_payload};
  }
}

///
///
xml_backend::xml_backend(const xml_backend& other)
  : backend{other}
{
  document_.reset(other.document_);
}

///
///
auto xml_backend::clone() const -> std::unique_ptr<backend>
{
  return std::make_unique<xml_backend>(*this);
}

///
///
auto xml_backend::text_scalars() const -> bool
{
  return true;
}

///
///
auto xml_backend::section(const std::string_view name) const -> std::optional<rfl::Generic>
{
  const auto element = root_element().child(std::string{name}.c_str());
  if(!element)
  {
    return std::nullopt;
  }
  auto fields = to_generic(element);
  if(const auto* const text = std::get_if<std::string>(&fields.get()); text != nullptr && is_blank(*text))
  {
    return rfl::Generic::Object{};
  }
  if(!std::holds_alternative<rfl::Generic::Object>(fields.get()))
  {
    throw exception_t{std::format("arude::config: '{}' is not a section.", name), config_error::invalid_payload};
  }
  return fields;
}

///
///
auto xml_backend::section(const std::string_view name, const rfl::Generic& fields) -> void
{
  check_name(name);
  const auto key = std::string{name};
  auto scratch = pugi::xml_document{};
  const auto fresh = scratch.append_child(key.c_str());
  fill(fresh, fields);
  auto parent = root_element();
  if(const auto old = parent.child(key.c_str()); !old.empty())
  {
    carry(old, fresh);
    parent.insert_copy_after(fresh, old);
    parent.remove_child(old);
  }
  else
  {
    parent.append_copy(fresh);
  }
}

///
///
auto xml_backend::erase(const std::string_view name) -> bool
{
  auto parent = root_element();
  const auto element = parent.child(std::string{name}.c_str());
  if(element.empty())
  {
    return false;
  }
  // The comments right in front of a section are about it, as TOML and JSON
  // see them, so they go with it.
  for(auto before = element.previous_sibling(); !before.empty() && before.type() == pugi::node_comment;)
  {
    const auto comment = before;
    before = before.previous_sibling();
    parent.remove_child(comment);
  }
  return parent.remove_child(element);
}

///
///
auto xml_backend::root() const -> rfl::Generic
{
  auto fields = to_generic(root_element());
  if(const auto* const text = std::get_if<std::string>(&fields.get()); text != nullptr && is_blank(*text))
  {
    return rfl::Generic::Object{};
  }
  if(!std::holds_alternative<rfl::Generic::Object>(fields.get()))
  {
    throw exception_t{"arude::config: the root element does not hold fields.", config_error::invalid_payload};
  }
  return fields;
}

///
///
auto xml_backend::root(const rfl::Generic& fields) -> void
{
  const auto old = root_element();
  auto scratch = pugi::xml_document{};
  // The root element keeps its name, which a hand-written file may have chosen.
  const auto fresh = scratch.append_child(old.name());
  fill(fresh, fields);
  carry(old, fresh);
  document_.insert_copy_after(fresh, old);
  document_.remove_child(old);
}

///
///
auto xml_backend::clear() -> bool
{
  auto element = root_element();
  const auto had_elements = !element.find_child(is_element).empty();
  while(!element.first_child().empty())
  {
    element.remove_child(element.first_child());
  }
  return had_elements;
}

///
///
auto xml_backend::render() const -> std::string
{
  auto writer = string_writer{};
  document_.save(writer, "  ", pugi::format_indent, pugi::encoding_utf8);
  return std::move(writer).text();
}

///
///
auto xml_backend::root_element() const -> pugi::xml_node
{
  return document_.document_element();
}

} // namespace

///
///
auto make_xml_backend(const std::string_view text) -> std::unique_ptr<backend>
{
  return std::make_unique<xml_backend>(text);
}

} // namespace arude::config::detail
