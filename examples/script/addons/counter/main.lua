---
--- \file
--- \copyright Copyright 2026 Adrian Rudin (arude).
--- SPDX-License-Identifier: AGPL-3.0-or-later
---
--- libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
--- LICENSING.md for the alternative MIT license available by arrangement.
---
--- The counter: a tick, a timer and a connection, all of which a reload
--- must take away before the new code adds its own.
---

local version = require("version")

local M = { tick_rate = 2 }

local ticks = 0

function M.init()
  player.sigs.position_changed:connect(function(seconds)
    player.show(string.format("counter %s heard %.1f", version, seconds))
  end)
  arude.timer.every(1, function()
    player.show("counter " .. version .. " timer")
  end)
end

function M.tick()
  ticks = ticks + 1
end

function M.shutdown()
  player.show(string.format("counter %s shuts down after %d ticks", version, ticks))
end

return M
