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

-- The C++ side passes the loader for the other embedded files, and the set of
-- read-only tables: every read-only proxy and every bound module, as keys, so
-- the guarded rawset() below knows them. Its keys are weak, so a proxy nobody
-- holds can still be collected.
local load_module, frozen = ...

local globals = _G
local raw_set = rawset

arude.table = load_module("table", frozen)
arude.string = load_module("string")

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
  local proxy = arude.table.readonly(t)
  proxy_of[t] = proxy
  for key, value in next, t do
    if type(value) == "table" then
      raw_set(t, key, freeze(value))
    end
  end
  return proxy
end

-- The string library is also reachable as the __index of every string's
-- metatable. Hiding that metatable leaves s:upper() working and the real table
-- out of reach.
getmetatable("").__metatable = false

-- Last, since it changes what this chunk sees too: the globals, every library
-- in them and arude become read-only, _G becomes their proxy, and the
-- environment reads through the proxy and hides its metatable.
local frozen_globals = freeze(globals)
local environment = getmetatable(_ENV)
environment.__index = frozen_globals
environment.__metatable = false
