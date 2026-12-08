---
--- \file
--- \copyright Copyright 2026 Adrian Rudin (arude).
--- SPDX-License-Identifier: AGPL-3.0-or-later
---
--- libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
--- LICENSING.md for the alternative MIT license available by arrangement.
---
--- The ledger: who is running, and what each addon registered, so that
--- unloading an addon releases exactly what it left behind. Internal; scripts
--- never see it. The modules that register things on a script's behalf,
--- signals, hooks, tasks and timers, are handed it through the prelude.
---

-- The C++ side passes the box holding the owner, the id of the addon whose
-- code is running, or nil for the host's own scripts. C++ sets it too, around
-- the calls it makes into an addon, and clears it whenever an outermost call
-- into Lua returns: a call the time limit stops unwinds through every frame
-- that would otherwise have put the previous owner back. It also passes
-- Lua's traceback and the function that reports a failure.
local owner_box, traceback, report = ...

local M = {}

-- What each owner registered: a set of entries, each with the order it was
-- made in and the function that releases it.
local entries = {}
local sequence = 0

-- The owner of the code running now, or nil.
function M.owner()
  return owner_box[1]
end

-- Calls fn(...) through xpcall as owner, and puts the previous owner back.
-- Returns what xpcall returns: whether fn finished, and its first result or
-- the error with its traceback.
function M.xpcall_as(owner, fn, ...)
  local previous = owner_box[1]
  owner_box[1] = owner
  local ok, result = xpcall(fn, traceback, ...)
  owner_box[1] = previous
  return ok, result
end

-- Calls fn(...), which must not raise, as owner, and returns what it returns.
function M.call_as(owner, fn, ...)
  local previous = owner_box[1]
  owner_box[1] = owner
  local results = table.pack(fn(...))
  owner_box[1] = previous
  return table.unpack(results, 1, results.n)
end

-- Records something the running owner registered, and the function that
-- releases it. Returns the entry, for forget() once the thing ends by itself,
-- or nil when no addon is running: the host's own scripts last as long as
-- the context.
function M.record(release)
  local owner = owner_box[1]
  if owner == nil then
    return nil
  end
  sequence = sequence + 1
  local entry = { sequence = sequence, release = release, owner = owner }
  local owned = entries[owner]
  if not owned then
    owned = {}
    entries[owner] = owned
  end
  owned[entry] = true
  return entry
end

-- Forgets an entry whose thing ended by itself, such as a connection that was
-- disconnected. nil is ignored.
function M.forget(entry)
  if entry then
    local owned = entries[entry.owner]
    if owned then
      owned[entry] = nil
    end
  end
end

-- Releases everything an owner registered, the latest first. A release that
-- fails is reported, and the rest still run.
function M.release(owner)
  local owned = entries[owner]
  entries[owner] = nil
  if not owned then
    return
  end
  local list = {}
  for entry in pairs(owned) do
    list[#list + 1] = entry
  end
  table.sort(list, function(a, b)
    return a.sequence > b.sequence
  end)
  for _, entry in ipairs(list) do
    local ok, err = M.xpcall_as(nil, entry.release)
    if not ok then
      report("Releasing what " .. owner .. " registered", err)
    end
  end
end

-- How many things an owner has registered and not yet ended.
function M.count(owner)
  local count = 0
  for _ in pairs(entries[owner] or {}) do
    count = count + 1
  end
  return count
end

return M
