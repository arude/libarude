///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "arude/sqlite/savepoint.hpp"

#include "arude/pimpl_owner.hpp"
#include "arude/sqlite/sqlite_error.hpp"
#include "sqlite/detail/impl.hpp"

#include <SQLiteCpp/Savepoint.h>

#include <format>
#include <memory>
#include <source_location>
#include <string_view>
#include <utility>

namespace arude::sqlite
{
namespace
{

///
/// Checks that a savepoint can still be ended.
///
/// \param ending The savepoint.
/// \param action What is to end it, for the message.
/// \param loc The caller, reported by an exception.
/// \throws exception_t sqlite_error::misuse if it is not active.
///
auto check_active(const savepoint& ending, const std::string_view action, const std::source_location loc) -> void
{
  if(!ending.active())
  {
    throw exception_t{
      std::format("arude::sqlite: {}() on a savepoint that is not active.", action), sqlite_error::misuse, loc};
  }
}

} // namespace

///
///
savepoint::~savepoint() = default;

///
///
savepoint::savepoint(savepoint&& other) noexcept = default;

///
///
auto savepoint::operator=(savepoint&& other) noexcept -> savepoint& = default;

///
///
auto savepoint::active() const -> bool
{
  return has_impl() && impl().active.has_value();
}

///
///
auto savepoint::release(const std::source_location loc) -> void
{
  check_active(*this, "release", loc);
  detail::translated("cannot release savepoint", {}, loc, [&]() -> void { impl().active->release(); });
  impl().active.reset();
}

///
///
auto savepoint::rollback(const std::source_location loc) -> void
{
  check_active(*this, "rollback", loc);
  // SQLite's ROLLBACK TO keeps the savepoint on its stack; the release after
  // it ends it, which is what rollback() promises.
  detail::translated(
    "cannot roll back savepoint",
    {},
    loc,
    [&]() -> void
    {
      impl().active->rollbackTo();
      impl().active->release();
    });
  impl().active.reset();
}

///
///
savepoint::savepoint(std::unique_ptr<impl_t> impl)
  : pimpl_owner{std::move(impl)}
{
}

} // namespace arude::sqlite
