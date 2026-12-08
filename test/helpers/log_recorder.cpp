///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "test/helpers/log_recorder.hpp"

#include "arude/log.hpp"
#include "arude/log_config.hpp"

#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace test_helpers
{

///
///
log_recorder::log_recorder()
{
  // What was logged while no session ran, by an earlier test, is buffered and
  // would be replayed into this test's first session. A session whose callback
  // drops everything takes it first.
  arude::detail::log_callback({});
  {
    const auto drain = arude::log_session::start(callback_log_config(arude::log_level::debug));
  }
  arude::detail::log_callback(
    [state = state_](const arude::log_record& record) -> void
    {
      const auto lock = std::scoped_lock{state->mutex};
      state->records.push_back(
        held_record{
          .level = record.level, .channel = std::string{record.channel}, .message = std::string{record.message}});
    });
}

///
///
log_recorder::~log_recorder()
{
  arude::detail::log_callback({});
}

///
///
auto log_recorder::on(const std::string_view channel) const -> std::vector<held_record>
{
  const auto lock = std::scoped_lock{state_->mutex};
  auto selected = std::vector<held_record>{};
  for(const auto& record : state_->records)
  {
    if(record.channel == channel)
    {
      selected.push_back(record);
    }
  }
  return selected;
}

///
///
auto callback_log_config(const arude::log_level level) -> arude::log_config
{
  auto config = arude::log_config{};
  config.console.reset();
  config.level = level;
  config.pattern = "%v";
  config.callback = arude::log_config::callback_sink{};
  return config;
}

} // namespace test_helpers
