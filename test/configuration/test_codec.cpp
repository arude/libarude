///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The conversion from rfl::Generic to a section, in arude/config/detail/codec.hpp:
/// numbers parsed from text, integers range checked, scalars stored as text.
///

#include "arude/config/config_error.hpp"
#include "arude/config/detail/codec.hpp"
#include "arude/config/document.hpp"
#include "test/configuration/helpers/config_test.hpp"

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <rfl/Generic.hpp>

#include <cmath>
#include <concepts>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace codec_test
{
namespace
{

///
/// A struct with one field of type T.
///
template<typename T>
struct holder
{
  T value{};
};

///
/// A section holding one field of type T.
///
template<typename T>
struct holder_section
{
  static constexpr auto version = std::uint32_t{1};

  T value{};
};

///
/// \param value The field's value.
/// \return A section's fields with one field named value.
///
auto fields_of(rfl::Generic value) -> rfl::Generic
{
  auto object = rfl::Generic::Object{};
  object.insert(std::string{"value"}, std::move(value));
  return object;
}

///
/// \tparam T The field's type.
/// \param value The field's value.
/// \param text_scalars Whether every scalar is stored as text.
/// \return Whether value reads into a field of type T.
///
template<typename T>
auto reads_as(rfl::Generic value, const bool text_scalars = false) -> bool
{
  return static_cast<bool>(arude::config::detail::decode<holder<T>>(fields_of(std::move(value)), text_scalars));
}

///
/// \tparam T The field's type.
/// \param value The field's value.
/// \param text_scalars Whether every scalar is stored as text.
/// \return What value reads as.
///
template<typename T>
auto read_as(rfl::Generic value, const bool text_scalars = false) -> T
{
  return arude::config::detail::decode<holder<T>>(fields_of(std::move(value)), text_scalars).value().value;
}

} // namespace
} // namespace codec_test

TEST_CASE("number_from_text parses a number with white space around it", "[config][codec]")
{
  CHECK(arude::config::detail::number_from_text<int>("42").value() == 42);
  CHECK(arude::config::detail::number_from_text<int>("  -7\n\t").value() == -7);
  CHECK(arude::config::detail::number_from_text<double>(" 1.5 ").value() == 1.5);
  CHECK(arude::config::detail::number_from_text<double>("1e3").value() == 1000.0);
  CHECK(std::isinf(arude::config::detail::number_from_text<double>("inf").value()));
  CHECK(std::isnan(arude::config::detail::number_from_text<double>("nan").value()));
}

TEST_CASE("number_from_text refuses text that is not exactly one number", "[config][codec]")
{
  CHECK_FALSE(arude::config::detail::number_from_text<int>(""));
  CHECK_FALSE(arude::config::detail::number_from_text<int>("   "));
  CHECK_FALSE(arude::config::detail::number_from_text<int>("12a"));
  CHECK_FALSE(arude::config::detail::number_from_text<int>("1 2"));
  CHECK_FALSE(arude::config::detail::number_from_text<int>("0x10"));
  CHECK_FALSE(arude::config::detail::number_from_text<int>("1.5"));
  CHECK_FALSE(arude::config::detail::number_from_text<int>("true"));
  CHECK_FALSE(arude::config::detail::number_from_text<double>("one"));
}

TEST_CASE("number_from_text refuses a number that does not fit", "[config][codec]")
{
  CHECK_FALSE(arude::config::detail::number_from_text<std::uint8_t>("256"));
  CHECK_FALSE(arude::config::detail::number_from_text<std::uint8_t>("-1"));
  CHECK_FALSE(arude::config::detail::number_from_text<std::int8_t>("-129"));
  CHECK(arude::config::detail::number_from_text<std::int8_t>("-128").value() == -128);
  CHECK(
    arude::config::detail::number_from_text<std::uint64_t>("18446744073709551615").value() ==
    std::numeric_limits<std::uint64_t>::max());
  CHECK_FALSE(arude::config::detail::number_from_text<std::uint64_t>("18446744073709551616"));
}

TEMPLATE_TEST_CASE(
  "an integer is read only where it fits the field",
  "[config][codec]",
  std::int8_t,
  std::uint8_t,
  std::int16_t,
  std::uint16_t,
  std::int32_t,
  std::uint32_t,
  std::int64_t)
{
  using limits_t = std::numeric_limits<TestType>;
  // The limits are numbers here, std::int8_t's included.
  const auto min = static_cast<std::int64_t>(limits_t::min()); // NOLINT(bugprone-signed-char-misuse)
  const auto max = static_cast<std::int64_t>(limits_t::max()); // NOLINT(bugprone-signed-char-misuse)

  CHECK(codec_test::read_as<TestType>(rfl::Generic{min}) == limits_t::min());
  CHECK(codec_test::read_as<TestType>(rfl::Generic{max}) == limits_t::max());
  if constexpr(!std::same_as<TestType, std::int64_t>)
  {
    CHECK_FALSE(codec_test::reads_as<TestType>(rfl::Generic{min - 1}));
    CHECK_FALSE(codec_test::reads_as<TestType>(rfl::Generic{max + 1}));
  }

  // The same through text, as XML stores it.
  CHECK(codec_test::read_as<TestType>(rfl::Generic{std::to_string(min)}, true) == limits_t::min());
  CHECK(codec_test::read_as<TestType>(rfl::Generic{std::to_string(max)}, true) == limits_t::max());
}

TEST_CASE("an unsigned 64-bit field reads every value up to the largest std::int64_t", "[config][codec]")
{
  const auto max = std::numeric_limits<std::int64_t>::max();

  CHECK(codec_test::read_as<std::uint64_t>(rfl::Generic{max}) == static_cast<std::uint64_t>(max));
  CHECK_FALSE(codec_test::reads_as<std::uint64_t>(rfl::Generic{std::int64_t{-1}}));
}

TEST_CASE("scalars are read only into a field of their kind", "[config][codec]")
{
  CHECK(codec_test::read_as<double>(rfl::Generic{std::int64_t{3}}) == 3.0);
  CHECK(codec_test::read_as<float>(rfl::Generic{0.5}) == 0.5F);
  CHECK_FALSE(codec_test::reads_as<int>(rfl::Generic{1.0}));
  CHECK_FALSE(codec_test::reads_as<int>(rfl::Generic{true}));
  CHECK_FALSE(codec_test::reads_as<int>(rfl::Generic{std::string{"1"}}));
  CHECK_FALSE(codec_test::reads_as<bool>(rfl::Generic{std::int64_t{1}}));
  CHECK_FALSE(codec_test::reads_as<bool>(rfl::Generic{std::string{"true"}}));
  CHECK_FALSE(codec_test::reads_as<double>(rfl::Generic{std::string{"1.5"}}));
  CHECK_FALSE(codec_test::reads_as<std::string>(rfl::Generic{std::int64_t{1}}));
}

TEST_CASE("with text scalars, booleans and numbers are parsed from text", "[config][codec]")
{
  CHECK(codec_test::read_as<bool>(rfl::Generic{std::string{"true"}}, true));
  CHECK_FALSE(codec_test::read_as<bool>(rfl::Generic{std::string{"false"}}, true));
  CHECK_FALSE(codec_test::reads_as<bool>(rfl::Generic{std::string{"True"}}, true));
  CHECK_FALSE(codec_test::reads_as<bool>(rfl::Generic{std::string{"1"}}, true));
  CHECK_FALSE(codec_test::reads_as<bool>(rfl::Generic{std::string{""}}, true));
  CHECK(codec_test::read_as<double>(rfl::Generic{std::string{"-2.25"}}, true) == -2.25);
  CHECK(codec_test::read_as<std::string>(rfl::Generic{std::string{"text"}}, true) == "text");
  CHECK_FALSE(codec_test::reads_as<int>(rfl::Generic{std::string{"x"}}, true));
}

TEST_CASE("with text scalars, empty text is an empty array or object", "[config][codec]")
{
  const auto empty = rfl::Generic{std::string{}};

  CHECK(codec_test::read_as<std::vector<int>>(empty, true).empty());
  CHECK(codec_test::reads_as<codec_test::holder<std::optional<int>>>(empty, true));
  CHECK_FALSE(codec_test::reads_as<std::vector<int>>(empty, false));
  CHECK_FALSE(codec_test::reads_as<std::vector<int>>(rfl::Generic{std::string{"x"}}, true));
}

TEST_CASE("read_section names the section and the version in its errors", "[config][codec]")
{
  const auto fields = codec_test::fields_of(rfl::Generic{std::string{"not a number"}});

  try
  {
    std::ignore = arude::config::detail::read_section<codec_test::holder_section<int>>(fields, 1, false, "numbers");
    FAIL("read_section() did not throw");
  }
  catch(const arude::config::exception_t& error)
  {
    CHECK(error.data() == arude::config::config_error::invalid_payload);
    CHECK(error.str().contains("'numbers'"));
    CHECK(error.str().contains("version 1"));
    CHECK(error.str().contains("value"));
  }

  CHECK(
    config_test::error_of(
      [&] -> void
      { std::ignore = arude::config::detail::read_section<codec_test::holder_section<int>>(fields, 2, false, "n"); }) ==
    arude::config::config_error::invalid_version);
}

TEST_CASE("with text scalars, white space around a boolean is ignored as it is around a number", "[config][codec]")
{
  CHECK(codec_test::read_as<bool>(rfl::Generic{std::string{" true "}}, true));
  CHECK_FALSE(codec_test::read_as<bool>(rfl::Generic{std::string{"\n  false\n"}}, true));
  CHECK(codec_test::read_as<std::int32_t>(rfl::Generic{std::string{"\n  12\n"}}, true) == 12);
  CHECK_FALSE(codec_test::reads_as<bool>(rfl::Generic{std::string{"tr ue"}}, true));
}

TEST_CASE("XML reads a value written on lines of its own", "[config][codec]")
{
  const auto file = arude::config::document::parse(
    R"(<config>
  <section>
    <version>
      1
    </version>
    <value>
      true
    </value>
  </section>
</config>
)",
    arude::config::file_format::xml);

  CHECK(file.get<codec_test::holder_section<bool>>("section").value);
}
