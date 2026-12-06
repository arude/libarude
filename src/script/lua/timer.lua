---
--- \file
--- \copyright Copyright 2026 Adrian Rudin (arude).
--- SPDX-License-Identifier: AGPL-3.0-or-later
---
--- libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
--- LICENSING.md for the alternative MIT license available by arrangement.
---
--- arude.timer: functions called once after a delay, or again and again at an interval.
---

-- The C++ side passes, through the prelude, the set of read-only tables, the
-- function that reports a failure, the context's clock in seconds, the
-- scheduler arude.tasks shares, and the ledger.
local frozen, report, now, schedule, ledger = ...

local M = {}

local timer_state = setmetatable({}, { __mode = "k" })

local timer_methods = {}

local timer_meta = {
  __index = function(timer, key)
    if key == "active" then
      return timer_state[timer].entry ~= nil
    end
    return timer_methods[key]
  end,
  __newindex = function(_, key)
    error("cannot change '" .. tostring(key) .. "' in a timer", 2)
  end,
  __metatable = false,
  __name = "arude.timer_handle",
}

---Stops the timer: its function is not called again. Cancelling twice does
---nothing.
function timer_methods.cancel(timer)
  local state = timer_state[timer]
  if not state then
    error("not a timer; call methods with ':', as in timer:cancel()", 2)
  end
  ledger.forget(state.ledger_entry)
  if state.entry then
    state.entry.cancelled = true
    state.entry = nil
  end
end

-- Makes a timer calling fn at due, and every interval after that if interval
-- is given.
local function start(what, seconds, fn, interval)
  if type(seconds) ~= "number" or seconds < 0 or (interval and seconds <= 0) then
    error(what .. " takes a number of seconds " .. (interval and "above zero" or "from zero"), 3)
  end
  if type(fn) ~= "function" then
    error(what .. " calls a function, not " .. type(fn), 3)
  end
  local timer = setmetatable({}, timer_meta)
  -- It runs as the addon that started it, which owns it until it stops.
  local state = { owner = ledger.owner() }
  state.ledger_entry = ledger.record(function()
    timer_methods.cancel(timer)
  end)
  timer_state[timer] = state
  frozen[timer] = true
  local function run(due)
    state.entry = nil
    if interval then
      -- Fallen behind, a timer runs once and goes on from now, rather than
      -- calling fn again for every interval it missed.
      local next_due = due + interval
      local time = now()
      if next_due <= time then
        next_due = time + interval
      end
      state.entry = schedule(next_due, function()
        run(next_due)
      end)
    else
      ledger.forget(state.ledger_entry)
    end
    local ok, err = ledger.xpcall_as(state.owner, fn)
    if not ok then
      report("A timer", err)
    end
  end
  local due = now() + seconds
  state.entry = schedule(due, function()
    run(due)
  end)
  return timer
end

---Calls fn once, after the given number of seconds on the context's clock. An
---error in it is reported. To wait inside the function, spawn a task.
---@param seconds number How long, from zero.
---@param fn function What to call.
---@return arude.timer_handle
function M.after(seconds, fn)
  return start("arude.timer.after", seconds, fn, nil)
end

---Calls fn every given number of seconds on the context's clock, until the
---timer is cancelled. A timer that falls behind calls fn once and carries on
---from then, rather than catching up.
---@param seconds number The interval, above zero.
---@param fn function What to call.
---@return arude.timer_handle
function M.every(seconds, fn)
  return start("arude.timer.every", seconds, fn, seconds)
end

return M
