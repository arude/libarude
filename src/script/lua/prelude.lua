---
--- \file
--- \copyright Copyright 2026 Adrian Rudin (arude).
--- SPDX-License-Identifier: AGPL-3.0-or-later
---
--- libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
--- LICENSING.md for the alternative MIT license available by arrangement.
---
--- Run once per state, after the C++ half of the base library and before any
--- script: adds the parts of arude written in Lua, then makes everything
--- scripts share read-only, so that no script can change what another one
--- sees. Scripts keep writing freely to their own environment.
---

-- The C++ side passes the loader for the other embedded files; the set of
-- read-only tables, with every read-only proxy and every bound module as keys,
-- so the guarded rawset() below knows them; and the table holding arude's
-- members, since arude is a module and refuses writes. The set's keys are weak,
-- so a proxy nobody holds can still be collected. The internal table carries
-- what C++ and this side hand each other out of scripts' reach: report, which
-- reports a failure, note_deprecated, now, the context's clock, owner_box,
-- the ledger's record of whose code is running, and vfs, the functions over
-- the context's files, come in; create_signal, deprecate_signal, the
-- scheduler of tasks and timers, the ledger, and addons and commands, which
-- the addon manager drives, go out.
local load_module, frozen, arude_members, internal = ...

local globals = _G
local raw_set = rawset
local error, type = error, type
local table_library = load_module("table", frozen)

-- rawset() would otherwise write straight into a proxy and shadow the table
-- behind it.
globals.rawset = function(t, key, value)
  if frozen[t] then
    error("cannot change '" .. tostring(key) .. "' in a read-only table", 2)
  end
  return raw_set(t, key, value)
end

-- The proxy made for each table, so a table met twice, or met again through a
-- cycle such as _G._G, gets the same one.
local proxy_of = setmetatable({}, { __mode = "k" })

-- Makes t read-only, and every table it holds as well, by replacing each of
-- them in t with its proxy. The proxy is made first, so a cycle back to t finds
-- it instead of recursing forever.
local function freeze(t)
  if frozen[t] then
    return t
  end
  if proxy_of[t] then
    return proxy_of[t]
  end
  local proxy = table_library.readonly(t)
  proxy_of[t] = proxy
  for key, value in next, t do
    if type(value) == "table" then
      raw_set(t, key, freeze(value))
    end
  end
  return proxy
end

-- Modules are read-only from the start, so freeze(globals) below does not
-- reach into arude; what is added to it here is frozen as it goes in.
arude_members.table = freeze(table_library)
arude_members.string = freeze(load_module("string"))
local ledger = load_module("ledger", internal.owner_box, arude_members.traceback, internal.report)
internal.ledger = ledger
local signals, create_signal, deprecate_signal =
  load_module("signals", frozen, internal.report, internal.note_deprecated, ledger)
arude_members.signals = freeze(signals)
internal.create_signal = create_signal
internal.deprecate_signal = deprecate_signal
local tasks, scheduler = load_module("tasks", frozen, arude_members.traceback, internal.report, internal.now, ledger)
arude_members.tasks = freeze(tasks)
arude_members.timer = freeze(load_module("timer", frozen, internal.report, internal.now, scheduler.schedule, ledger))
internal.scheduler = scheduler
arude_members.hooks = freeze(load_module("hooks", frozen, internal.report, ledger))

-- arude.vfs over some files. Loaded again for each addon, over its own, after
-- scripts may have changed their environment; so it is handed error and type
-- as they are now, and reaches for nothing else.
local function vfs_over(functions)
  return freeze(load_module("vfs", functions, error, type))
end
arude_members.vfs = vfs_over(internal.vfs)
internal.vfs = nil

-- The string library is also reachable as the __index of every string's
-- metatable. Hiding that metatable leaves s:upper() working and the real table
-- out of reach.
getmetatable("").__metatable = false

-- Last, since it changes what this chunk sees too: the globals and every
-- library in them become read-only, _G becomes their proxy, and the
-- environment reads through the proxy and hides its metatable.
local frozen_globals = freeze(globals)
local environment = getmetatable(_ENV)
environment.__index = frozen_globals
environment.__metatable = false

-- Addons' environments read through the frozen globals too, so arude.addons
-- comes after them. arude reads its members as they are, so it still sees it.
local commands, command_functions = load_module("commands", ledger)
arude_members.commands = freeze(commands)
internal.commands = command_functions
local addons, addon_functions =
  load_module("addons", frozen, ledger, frozen_globals, internal, vfs_over, command_functions)
arude_members.addons = freeze(addons)
internal.addons = addon_functions
