///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Tests of arude::detail::extract_function_signature, the parse behind
/// arude::function_signature.
///

#include "arude/function_signature.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string_view>

// As for extract_type_name: only one compiler's spelling is ever compiled, so
// signatures captured from all three are fed to the parser, which then tests
// every branch on every platform. The checks run at run time rather than in a
// static_assert so that coverage sees them.

namespace
{

///
/// Parses a signature.
/// \param signature Compiler-generated signature.
/// \return What extract_function_signature() makes of it.
///
auto parse(const std::string_view signature) -> std::string_view
{
  return arude::detail::extract_function_signature(signature);
}

} // namespace

SCENARIO("extract_function_signature reads gcc signatures", "[function_signature]")
{
  GIVEN("signatures as gcc writes them")
  {
    THEN("each is cut down to its name and parameters")
    {
      REQUIRE(parse("int ns::widget::size() const") == "ns::widget::size() const");
      REQUIRE(parse("void ns::tpl(T) [with T = int]") == "ns::tpl(T)");
      REQUIRE(parse("void {anonymous}::helper(int)") == "{anonymous}::helper(int)");
      REQUIRE(parse("void ns::functor::operator()(int) const") == "ns::functor::operator()(int) const");
      REQUIRE(parse("ns::node* ns::ptr::operator->() const") == "ns::ptr::operator->() const");
      REQUIRE(parse("void ns::widget::reset() & noexcept") == "ns::widget::reset()");
    }
  }
}

SCENARIO("extract_function_signature reads clang signatures", "[function_signature]")
{
  GIVEN("signatures as clang writes them")
  {
    THEN("each is cut down to its name and parameters")
    {
      REQUIRE(parse("void (anonymous namespace)::helper(int)") == "(anonymous namespace)::helper(int)");
      REQUIRE(parse("int *ns::make()") == "ns::make()");
      REQUIRE(parse("const std::string &ns::widget::name() const") == "ns::widget::name() const");
    }
  }
}

SCENARIO("extract_function_signature reads msvc signatures", "[function_signature]")
{
  GIVEN("signatures as msvc writes them")
  {
    THEN("each loses its return type and calling convention")
    {
      REQUIRE(parse("int __cdecl ns::widget::size(void) const") == "ns::widget::size(void) const");
      REQUIRE(parse("void __cdecl ns::functor::operator ()(int) const") == "ns::functor::operator ()(int) const");
      REQUIRE(parse("class std::vector<int,class std::allocator<int> > __cdecl ns::list(void)") == "ns::list(void)");
    }
  }
}

SCENARIO("extract_function_signature leaves what it cannot parse unchanged", "[function_signature]")
{
  GIVEN("a signature with nothing ahead of the name")
  {
    THEN("the whole of it is the name")
    {
      REQUIRE(parse("main()") == "main()");
    }
  }

  GIVEN("text that is not a well-formed signature")
  {
    THEN("it comes back as it was")
    {
      REQUIRE(parse("not a signature") == "not a signature");
      REQUIRE(parse("void ns::f(int") == "void ns::f(int");
      REQUIRE(parse("void ns::x::operator(") == "void ns::x::operator(");
    }
  }
}
