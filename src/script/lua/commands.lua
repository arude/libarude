---
--- \file
--- \copyright Copyright 2026 Adrian Rudin (arude).
--- SPDX-License-Identifier: AGPL-3.0-or-later
---
--- libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
--- LICENSING.md for the alternative MIT license available by arrangement.
---
--- arude.commands: the commands addons declare in their manifests, which menus, keys and the command palette run.
---

-- The C++ side passes, through the prelude, the ledger. The addon manager
-- gets the second result, through addons.lua: the functions it declares,
-- forgets and runs commands with.
local ledger = ...

-- Taken now: this chunk's environment is the host scripts', which they can
-- write to.
local error, pairs, tostring, type = error, pairs, tostring, type

local M = {}

-- The addon declaring each command, by the command's id.
local declared = {}

-- Each command implemented: the function, by the command's id.
local implemented = {}

---Implements a command the addon declares in its manifest. The host runs it
---from a menu, a key or the command palette, as the addon; an error in it is
---reported. Each command is implemented once, and only by its addon; what
---it implemented goes when the addon is unloaded.
---@param id string The command's id, as in "subtitle_tools.shift_forward".
---@param fn function What it runs, called with no arguments.
function M.implement(id, fn)
  if type(id) ~= "string" then
    error("arude.commands.implement takes a command's id as a string, not " .. type(id), 2)
  end
  if type(fn) ~= "function" then
    error("arude.commands.implement takes a function, not " .. type(fn), 2)
  end
  local owner = ledger.owner()
  if owner == nil then
    error("only an addon implements commands, the ones its manifest declares", 2)
  end
  if declared[id] ~= owner then
    error("command '" .. id .. "' is not one addon " .. owner .. " declares", 2)
  end
  if implemented[id] then
    error("command '" .. id .. "' is implemented already", 2)
  end
  implemented[id] = fn
end

-- Records the commands an addon declares, as it is loaded.
local function declare(addon, ids)
  for _, id in pairs(ids) do
    declared[id] = addon
  end
end

-- Forgets the commands of an addon, and their implementations, as it is
-- removed.
local function forget(addon)
  for id, owner in pairs(declared) do
    if owner == addon then
      declared[id] = nil
      implemented[id] = nil
    end
  end
end

-- Runs a command as its addon. Returns true, or false and why not.
local function run(id)
  local fn = implemented[id]
  if not fn then
    return false, "command '" .. tostring(id) .. "' is not implemented"
  end
  return ledger.xpcall_as(declared[id], fn)
end

return M, { declare = declare, forget = forget, run = run }
