---
--- \file
--- \copyright Copyright 2026 Adrian Rudin (arude).
--- SPDX-License-Identifier: AGPL-3.0-or-later
---
--- libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
--- LICENSING.md for the alternative MIT license available by arrangement.
---
--- arude.signals: signals scripts connect callbacks to, and create for each other.
---

-- The C++ side passes the set of read-only tables, the function that reports
-- a failure, the one that notes the use of a deprecated signal, and the
-- ledger, which also calls the callbacks. It gets create() and deprecate() back,
-- through the prelude, for the signals it binds.
local frozen, report, note_deprecated, ledger = ...

local M = {}

-- Everything about a signal or a connection, kept out of scripts' reach: the
-- objects scripts hold are empty, read-only tables.
local signal_state = setmetatable({}, { __mode = "k" })
local connection_state = setmetatable({}, { __mode = "k" })

local function refuse(_, key)
  error("cannot change '" .. tostring(key) .. "' in a signal or a connection", 2)
end

local function state_of(object)
  local state = signal_state[object]
  if not state then
    error("not a signal; call methods with ':', as in sig:connect(fn)", 3)
  end
  return state
end

local connection_methods = {}

local connection_meta = {
  __index = function(connection, key)
    if key == "connected" then
      return connection_state[connection].slot.connected
    end
    return connection_methods[key]
  end,
  __newindex = refuse,
  __metatable = false,
  __name = "arude.connection",
}

---Disconnects the callback. Disconnecting twice does nothing.
function connection_methods.disconnect(connection)
  local state = connection_state[connection]
  if not state then
    error("not a connection; call methods with ':', as in conn:disconnect()", 2)
  end
  state.slot.connected = false
  ledger.forget(state.slot.entry)
end

local signal_methods = {}

local signal_meta = {
  __index = signal_methods,
  __newindex = refuse,
  __metatable = false,
  __name = "arude.signal",
  __tostring = function(signal)
    return "signal " .. signal_state[signal].name
  end,
}

-- Adds a callback; once makes it disconnect itself before its first call.
local function add(signal, callback, once)
  local state = state_of(signal)
  if type(callback) ~= "function" then
    error("a signal's callback must be a function, not " .. type(callback), 3)
  end
  if state.deprecated then
    note_deprecated(state.name)
  end
  -- A callback runs as the addon that connected it, and goes when it does.
  local slot = { callback = callback, connected = true, once = once, owner = ledger.owner() }
  slot.entry = ledger.record(function()
    slot.connected = false
  end)
  -- Disconnected slots are dropped here, so a signal connected and
  -- disconnected over and over does not grow.
  local slots = {}
  for _, existing in ipairs(state.slots) do
    if existing.connected then
      slots[#slots + 1] = existing
    end
  end
  slots[#slots + 1] = slot
  state.slots = slots
  local connection = setmetatable({}, connection_meta)
  connection_state[connection] = { slot = slot }
  frozen[connection] = true
  return connection
end

---Connects a callback, which is called with the signal's arguments each time
---it is emitted, until it is disconnected.
function signal_methods.connect(signal, callback)
  return add(signal, callback, false)
end

---Connects a callback for the next emission only.
function signal_methods.once(signal, callback)
  return add(signal, callback, true)
end

---Emits the signal: calls every callback, in the order they were connected.
---Only a signal a script created, or one the host lets scripts emit, can be.
function signal_methods.emit(signal, ...)
  local state = state_of(signal)
  if not state.emit then
    error("signal " .. state.name .. " cannot be emitted by scripts", 2)
  end
  return state.emit(...)
end

-- Calls every connected callback with the arguments, each in a protected call,
-- so one that fails is reported and the rest still run. before, if given, is
-- asked before each callback and stops the delivery once it says no; after,
-- if given, is handed the first result of each callback that finished.
local function deliver(state, before, after, ...)
  -- The list as it was when the delivery began: a callback connected by
  -- another is called from the next emission on.
  for _, slot in ipairs(state.slots) do
    if before and not before() then
      break
    end
    if slot.connected then
      if slot.once then
        slot.connected = false
        ledger.forget(slot.entry)
      end
      local ok, result = ledger.xpcall_as(slot.owner, slot.callback, ...)
      if not ok then
        report("A callback of " .. state.name, result)
      elseif after then
        after(result)
      end
    end
  end
end

-- Makes a signal: the object scripts see, and its deliver function, which
-- only the C++ side holds. emit, if given, is what sig:emit() calls; without
-- it scripts cannot emit the signal.
local function create(name, emit)
  local signal = setmetatable({}, signal_meta)
  local state = { name = name, slots = {}, emit = emit }
  signal_state[signal] = state
  frozen[signal] = true
  return signal, function(before, after, ...)
    deliver(state, before, after, ...)
  end
end

-- Marks a signal deprecated: connecting to it notes the use, which warns the
-- first time.
local function deprecate(signal)
  state_of(signal).deprecated = true
end

---Creates a signal for scripts to share, through an addon's exports for
---example. Its callbacks run as soon as it is emitted, before emit() returns.
---@param name? string What errors and logs call it.
---@return arude.signal
function M.new(name)
  local signal, run
  signal, run = create(name or "(script signal)", function(...)
    run(nil, nil, ...)
  end)
  return signal
end

return M, create, deprecate
