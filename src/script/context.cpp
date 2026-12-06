///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "arude/script/context.hpp"

#include "arude/pimpl_owner.hpp"
#include "arude/script/context_options.hpp"
#include "arude/script/registry.hpp"
#include "arude/script/vfs.hpp"
#include "script/detail/context_impl.hpp"
#include "script/lib/base_library.hpp"

#include <lua.h>

#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>

namespace arude::script
{

///
///
context::~context() = default;

///
///
context::context(context&& other) noexcept = default;

///
///
auto context::operator=(context&& other) noexcept -> context& = default;

///
///
auto context::create(context_options options, const std::source_location loc) -> context
{
  auto impl = std::make_unique<impl_t>(std::move(options));
  impl->open(loc);
  return context{std::move(impl)};
}

///
///
auto context::options() const -> const context_options&
{
  return impl().options();
}

///
///
auto context::file_system() -> vfs&
{
  return impl().file_system();
}

///
///
auto context::file_system() const -> const vfs&
{
  return impl().file_system();
}

///
///
auto context::calling_file_system() -> std::shared_ptr<const vfs>
{
  return impl().calling_file_system();
}

///
///
auto context::memory_used() const -> std::size_t
{
  return impl().memory_used();
}

///
///
auto context::bindings() -> registry&
{
  return impl().bindings();
}

///
///
auto context::bindings() const -> const registry&
{
  return impl().bindings();
}

///
///
auto context::state() -> lua_State&
{
  return impl().state();
}

///
///
auto context::run(const std::string_view code, const std::string_view chunk_name, const std::source_location loc)
  -> void
{
  auto& self = impl();
  self.load(code, chunk_name, loc);
  self.call(0, 0, loc);
}

///
///
auto context::evaluate(const std::string_view code, const std::source_location loc) -> std::string
{
  return impl().evaluate(code, loc);
}

///
///
auto context::run_pending() -> std::size_t
{
  return impl().mailbox()->run_pending();
}

///
///
auto context::run_due(const std::chrono::steady_clock::time_point now) -> std::size_t
{
  return detail::run_due(impl().state(), now);
}

///
///
auto context::next_due() -> std::optional<std::chrono::steady_clock::time_point>
{
  return detail::next_due(impl().state());
}

///
///
context::context(std::unique_ptr<impl_t> impl)
  : pimpl_owner{std::move(impl)}
{
}

} // namespace arude::script
