---
--- \file
--- \copyright Copyright 2026 Adrian Rudin (arude).
--- SPDX-License-Identifier: AGPL-3.0-or-later
---
--- libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
--- LICENSING.md for the alternative MIT license available by arrangement.
---
--- The greeter: a command, a setting, a saved variable and a file in data:.
---

local id = ...

-- Kept between runs, since the manifest lists it as a saved variable.
GreeterDB = GreeterDB or { runs = 0 }

local M = {}

function M.init()
  GreeterDB.runs = GreeterDB.runs + 1
  arude.commands.implement("greeter.greet", function()
    local line = string.format("%s from %s, run %d", addon.settings.greeting, id, GreeterDB.runs)
    player.show(line)
    assert(arude.vfs.append("data:/greetings.txt", line .. "\n"))
  end)
  player.sigs.position_changed:connect(function(seconds)
    player.show(string.format("greeter heard %.1f", seconds))
  end)
  addon.sigs.settings_changed:connect(function(_, value)
    player.show("greeter now says " .. value)
  end)
end

return M
