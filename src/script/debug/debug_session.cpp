///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "arude/script/debug/debug_session.hpp"

#include "arude/exception_report.hpp"
#include "arude/log.hpp"
#include "arude/pimpl_owner.hpp"
#include "arude/script/context.hpp"
#include "arude/script/engine.hpp"
#include "script/debug/debugger.hpp"
#include "script/detail/context_impl.hpp"

#include <memory>
#include <string_view>
#include <utility>

namespace arude::script
{

///
/// The engine, and the debugger the context shares.
///
class debug_session::impl_t final
{
public: // Structors / Operators
  ///
  /// Attaches the debugger, on the core thread.
  /// \param lua The engine.
  /// \param send Where messages go.
  ///
  impl_t(engine& lua, send_t send);

  ///
  /// Closes the debugger, and detaches it on the core thread unless a newer
  /// one has replaced it.
  ///
  ~impl_t() noexcept;

  impl_t(const impl_t&) = delete;
  impl_t(impl_t&&) = delete;
  auto operator=(const impl_t&) -> impl_t& = delete;
  auto operator=(impl_t&&) -> impl_t& = delete;

public: // Methods
  ///
  /// \copydoc debug_session::receive
  ///
  auto receive(std::string_view message) -> void;

private: // Variables
  engine* lua_ = nullptr;
  std::shared_ptr<detail::debugger> debugger_;
};

///
///
debug_session::impl_t::impl_t(engine& lua, send_t send)
  : lua_{&lua}
  , debugger_{std::make_shared<detail::debugger>(std::move(send))}
{
  lua_->post(
    [debugger = debugger_](context& core) -> void
    { context::impl_t::owner_of(core.state()).attach_debugger(debugger); });
}

///
///
debug_session::impl_t::~impl_t() noexcept
{
  debugger_->close();
  // The context keeps it until then, so nothing it holds goes too early. If
  // even that cannot be posted, it stays attached, closed, doing nothing.
  try
  {
    lua_->post(
      [debugger = std::move(debugger_)](context& core) -> void
      {
        auto& owner = context::impl_t::owner_of(core.state());
        if(owner.debugger() == debugger.get())
        {
          owner.attach_debugger(nullptr);
        }
      });
  }
  catch(...)
  {
    try
    {
      log(log_level::warn, "arude.script", exception_report());
    }
    catch(...) // NOLINT(bugprone-empty-catch): nothing left to report through; it stays attached, closed.
    {
    }
  }
}

///
///
auto debug_session::impl_t::receive(const std::string_view message) -> void
{
  debugger_->receive(message);
}

///
///
debug_session::debug_session(engine& lua, send_t send)
  : pimpl_owner{std::make_unique<impl_t>(lua, std::move(send))}
{
}

///
///
debug_session::~debug_session() = default;

///
///
debug_session::debug_session(debug_session&& other) noexcept = default;

///
///
auto debug_session::operator=(debug_session&& other) noexcept -> debug_session& = default;

///
///
auto debug_session::receive(const std::string_view message) -> void
{
  impl().receive(message);
}

} // namespace arude::script
