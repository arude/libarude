///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// resolve_addons(): dependencies, conflicts, ordering and cycles.
///

#include "arude/script/addon/addon_manifest.hpp"
#include "arude/script/addon/addon_resolution.hpp"
#include "arude/script/addon/addon_version.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <functional>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{

///
/// A manifest with an id and version, and what it asks for.
///
struct addon_spec final
{
  std::string id;                                 ///< Its id.
  std::string version = "1.0";                    ///< Its version.
  std::vector<std::string> dependencies;          ///< As a manifest writes them.
  std::vector<std::string> optional_dependencies; ///< As a manifest writes them.
  std::vector<std::string> conflicts;             ///< As a manifest writes them.
  std::vector<std::string> load_before;           ///< Ids.
  std::vector<std::string> load_after;            ///< Ids.
};

///
/// \param texts Requirements as a manifest writes them.
/// \return Them, read.
///
auto requirements_of(const std::vector<std::string>& texts) -> std::vector<arude::script::addon_requirement>
{
  auto requirements = std::vector<arude::script::addon_requirement>{};
  for(const auto& text : texts)
  {
    auto requirement = arude::script::parse_addon_requirement(text);
    if(!requirement)
    {
      throw std::invalid_argument{text};
    }
    requirements.push_back(*requirement);
  }
  return requirements;
}

///
/// \param specs The addons.
/// \return How resolve_addons() resolves them.
///
auto resolve(const std::initializer_list<addon_spec> specs) -> arude::script::addon_resolution
{
  auto manifests = std::vector<arude::script::addon_manifest>{};
  for(const auto& spec : specs)
  {
    auto manifest = arude::script::addon_manifest{};
    manifest.id = spec.id;
    manifest.version = arude::script::parse_addon_version(spec.version).value_or(arude::script::addon_version{});
    manifest.dependencies = requirements_of(spec.dependencies);
    manifest.optional_dependencies = requirements_of(spec.optional_dependencies);
    manifest.conflicts = requirements_of(spec.conflicts);
    manifest.load_before = spec.load_before;
    manifest.load_after = spec.load_after;
    manifests.push_back(std::move(manifest));
  }
  auto references = std::vector<std::reference_wrapper<const arude::script::addon_manifest>>{};
  for(const auto& manifest : manifests)
  {
    references.emplace_back(manifest);
  }
  return arude::script::resolve_addons(references);
}

///
/// \param resolution A resolution.
/// \param id An addon.
/// \return Why it failed, or empty if it did not.
///
auto failure_of(const arude::script::addon_resolution& resolution, const std::string_view id) -> std::string
{
  const auto failure = std::ranges::find(resolution.failures, id, &arude::script::addon_failure::id);
  return failure == resolution.failures.end() ? std::string{} : failure->message;
}

} // namespace

SCENARIO("Addons load after what they depend on, and otherwise by id", "[script][addons]")
{
  THEN("independent addons load by id")
  {
    REQUIRE(resolve({{.id = "c"}, {.id = "a"}, {.id = "b"}}).order == std::vector<std::string>{"a", "b", "c"});
  }

  THEN("dependencies, optional dependencies and load_after come first; load_before comes after")
  {
    const auto resolution = resolve({
      {.id = "a", .dependencies = {"z >=1.0"}},
      {.id = "b", .optional_dependencies = {"y"}},
      {.id = "c", .load_after = {"x"}},
      {.id = "w", .load_before = {"a"}},
      {.id = "x"},
      {.id = "y"},
      {.id = "z", .version = "1.5"},
    });
    REQUIRE(resolution.failures.empty());
    REQUIRE(resolution.order == std::vector<std::string>{"w", "x", "c", "y", "b", "z", "a"});
  }

  THEN("what is named but not there, and an optional dependency of the wrong version, do not order anything")
  {
    const auto resolution = resolve({
      {.id = "a", .optional_dependencies = {"missing", "b >=2"}, .load_before = {"gone"}, .load_after = {"absent"}},
      {.id = "b", .load_after = {"a"}},
    });
    REQUIRE(resolution.failures.empty());
    REQUIRE(resolution.order == std::vector<std::string>{"a", "b"});
  }
}

SCENARIO("Addons whose requirements cannot be met fail, and so does what depends on them", "[script][addons]")
{
  THEN("a missing dependency, a wrong version and a conflict each fail their addon, saying why")
  {
    const auto resolution = resolve({
      {.id = "needs_missing",    .dependencies = {"libfoo >=1.0"}},
      {  .id = "needs_newer",         .dependencies = {"old >=2"}},
      {          .id = "old",                    .version = "1.4"},
      {   .id = "conflicted",             .conflicts = {"old <2"}},
      {     .id = "tolerant", .conflicts = {"old >=2", "missing"}},
    });
    REQUIRE(failure_of(resolution, "needs_missing") == "it needs libfoo >=1.0.0, which is missing");
    REQUIRE(failure_of(resolution, "needs_newer") == "it needs old >=2.0.0, and old is version 1.4.0");
    REQUIRE(failure_of(resolution, "conflicted") == "it conflicts with old <2.0.0, which is there in version 1.4.0");
    REQUIRE(resolution.order == std::vector<std::string>{"old", "tolerant"});
  }

  THEN("failure spreads through dependencies, but not through optional ones or ordering")
  {
    const auto resolution = resolve({
      {.id = "broken", .dependencies = {"missing"}},
      {.id = "middle", .dependencies = {"broken"}},
      {.id = "top", .dependencies = {"middle"}},
      {.id = "relaxed", .optional_dependencies = {"broken"}, .load_after = {"middle"}},
    });
    REQUIRE(failure_of(resolution, "middle") == "it needs broken, which failed");
    REQUIRE(failure_of(resolution, "top") == "it needs middle, which failed");
    REQUIRE(resolution.order == std::vector<std::string>{"relaxed"});
  }
}

SCENARIO("A cycle in the load order fails the addons in it", "[script][addons]")
{
  THEN("each member of a cycle fails, naming it, and what only waited on it still loads")
  {
    const auto resolution = resolve({
      {.id = "a", .dependencies = {"b"}},
      {.id = "b", .load_after = {"c"}},
      {.id = "c", .load_after = {"a"}},
      {.id = "d", .load_after = {"c"}},
      {.id = "e", .dependencies = {"a"}},
      {.id = "self", .load_after = {"self"}},
      {.id = "z"},
    });
    REQUIRE(failure_of(resolution, "a") == "its load order runs in a cycle through a, b, c");
    REQUIRE(failure_of(resolution, "b") == failure_of(resolution, "a"));
    REQUIRE(failure_of(resolution, "c") == failure_of(resolution, "a"));
    REQUIRE(failure_of(resolution, "e") == "it needs a, which failed");
    REQUIRE(failure_of(resolution, "self") == "its load order runs in a cycle through self");
    REQUIRE(resolution.order == std::vector<std::string>{"d", "z"});
  }
}
