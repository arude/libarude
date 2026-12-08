---
--- \file
--- \copyright Copyright 2026 Adrian Rudin (arude).
--- SPDX-License-Identifier: AGPL-3.0-or-later
---
--- libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
--- LICENSING.md for the alternative MIT license available by arrangement.
---
--- arude.addons: the other addons, and what they share.
---

-- The C++ side passes, through the prelude, the set of read-only tables, the
-- ledger, the read-only globals every addon's environment falls back to, the
-- internal table, where the addon manager puts addon_tick_rate while it
-- exists, the function making an arude.vfs over other files, and the
-- functions of arude.commands that declare and forget an addon's commands.
-- The manager gets the second result: the functions it loads, initialises,
-- ticks and removes addons with.
local frozen, ledger, globals, internal, vfs_over, command_functions = ...

-- Taken now: this chunk's environment is the host scripts', which they can
-- write to.
local error, load, setmetatable, tostring, type = error, load, setmetatable, tostring, type

local M = {}

-- Each addon while it is loaded, by id: its environment, ns, handle and
-- module, and once it is initialised, what arude.addons.get() gives.
local loaded = {}

local handle_state = setmetatable({}, { __mode = "k" })

local function refuse_setting(_, key)
  error("cannot change setting '" .. tostring(key) .. "'; settings change through the application", 2)
end

local function refuse_signal(_, key)
  error("cannot change '" .. tostring(key) .. "' in an addon's signals", 2)
end

local handle_methods = {}

local handle_meta = {
  __index = function(handle, key)
    local state = handle_state[handle]
    if key == "id" or key == "name" or key == "version" then
      return state[key]
    elseif key == "settings" then
      return state.settings_view
    elseif key == "sigs" then
      return state.sigs
    end
    return handle_methods[key]
  end,
  __newindex = function(_, key)
    error("cannot change '" .. tostring(key) .. "' in an addon", 2)
  end,
  __metatable = false,
  __name = "arude.addon",
}

local function is_rate(hz)
  return type(hz) == "number" and hz >= 1 and hz <= 1000
end

---Returns how often the addon's tick runs, or changes it, from 1 to 1000
---times a second. A change takes effect at once.
---@param hz number? The new rate; nil only asks.
---@return number hz The rate.
function handle_methods.tick_rate(handle, hz)
  local state = handle_state[handle]
  if not state then
    error("not an addon; call methods with ':', as in addon:tick_rate()", 2)
  end
  if hz ~= nil and not is_rate(hz) then
    error("addon:tick_rate() takes a rate from 1 to 1000 Hz, not " .. tostring(hz), 2)
  end
  local tick_rate = internal.addon_tick_rate
  if not tick_rate then
    error("the addon manager is gone", 2)
  end
  return tick_rate(state.id, hz)
end

-- The shared arude, which an addon's own reads through to.
local shared_arude = globals.arude

-- Makes the arude an addon sees: the shared one, but for a vfs over its own
-- files.
local function arude_with(vfs)
  local arude = setmetatable({}, {
    __index = function(_, key)
      if key == "vfs" then
        return vfs
      end
      return shared_arude[key]
    end,
    __newindex = function(_, key)
      error("cannot change '" .. tostring(key) .. "' in arude", 2)
    end,
    __metatable = false,
    __name = "arude",
  })
  frozen[arude] = true
  return arude
end

-- Makes an addon's environment, reading through to the globals, and its ns
-- and handle. Its arude.vfs reaches the files the functions given work on,
-- and _G is the environment, so the shared arude is out of reach. The
-- commands it declares become its own to implement. C++ adds require and
-- load, which need its files too.
local function create(id, name, version, vfs_functions, commands, settings)
  local handle = setmetatable({}, handle_meta)
  local settings_changed, deliver_settings = internal.create_signal("addon.sigs.settings_changed")
  local sigs = setmetatable({}, {
    __index = { settings_changed = settings_changed },
    __newindex = refuse_signal,
    __metatable = false,
  })
  local settings_view = setmetatable({}, { __index = settings, __newindex = refuse_setting, __metatable = false })
  frozen[sigs] = true
  frozen[settings_view] = true
  handle_state[handle] = {
    id = id,
    name = name,
    version = version,
    settings = settings,
    settings_view = settings_view,
    sigs = sigs,
    deliver_settings = deliver_settings,
  }
  frozen[handle] = true
  local environment = setmetatable(
    { addon = handle, arude = arude_with(vfs_over(vfs_functions)) },
    { __index = globals, __metatable = false }
  )
  environment._G = environment
  command_functions.declare(id, commands)
  local ns = {}
  loaded[id] = { environment = environment, ns = ns, handle = handle }
  return environment, ns
end

-- Runs the entry file as the addon, with its id and ns, and keeps the module
-- it returns. Returns true, whether the module has a tick, and the rate it
-- starts with, nil for the default; or false and why not.
local function run_entry(id, source, path)
  local entry = loaded[id]
  -- Named for the addon too, so that tracebacks and the debugger tell one
  -- addon's main.lua from another's.
  local chunk, problem = load(source, "@" .. id .. ":addon:/" .. path, "t", entry.environment)
  if not chunk then
    return false, problem
  end
  local ok, module = ledger.xpcall_as(id, chunk, id, entry.ns)
  if not ok then
    return false, module
  end
  if module == nil then
    module = {}
  elseif type(module) ~= "table" then
    return false, "its entry file returned a " .. type(module) .. ", not a table"
  end
  local rate, tick = module.tick_rate, module.tick
  if rate ~= nil and not is_rate(rate) then
    return false, "its tick_rate is " .. tostring(rate) .. ", not a rate from 1 to 1000 Hz"
  end
  if tick ~= nil and type(tick) ~= "function" then
    return false, "its tick is a " .. type(tick) .. ", not a function"
  end
  entry.module = module
  return true, nil, tick ~= nil, rate
end

-- Calls one of the module's functions as the addon, if it has one by that
-- name. Returns true, or false and the error.
local function call(id, name, ...)
  local fn = loaded[id].module[name]
  if fn == nil then
    return true
  end
  if type(fn) ~= "function" then
    return false, "its " .. name .. " is a " .. type(fn) .. ", not a function"
  end
  return ledger.xpcall_as(id, fn, ...)
end

local function init(id)
  local ok, problem = call(id, "init")
  if ok then
    local entry = loaded[id]
    local state = handle_state[entry.handle]
    local info = setmetatable({}, {
      __index = { id = id, name = state.name, version = state.version, exports = entry.module.exports },
      __newindex = function(_, key)
        error("cannot change '" .. tostring(key) .. "' in an addon's info", 2)
      end,
      __metatable = false,
    })
    frozen[info] = true
    entry.info = info
  end
  return ok, problem
end

local function tick(id, dt)
  return call(id, "tick", dt)
end

local function shutdown(id)
  loaded[id].info = nil
  return call(id, "shutdown")
end

-- Changes a setting the manager has checked, and tells the addon.
local function set_setting(id, key, value)
  local entry = loaded[id]
  if entry then
    local state = handle_state[entry.handle]
    state.settings[key] = value
    state.deliver_settings(nil, nil, key, value)
  end
end

-- The addon's environment, where its saved variables are.
local function environment(id)
  local entry = loaded[id]
  return entry and entry.environment
end

-- Forgets the addon, and releases what it registered.
local function remove(id)
  loaded[id] = nil
  ledger.release(id)
  command_functions.forget(id)
end

---Returns another addon, if it is loaded and initialised. To be sure it is
---initialised first, depend on it in the manifest.
---@param id string The addon's id.
---@return arude.addon_info?
function M.get(id)
  if type(id) ~= "string" then
    error("arude.addons.get takes an addon's id as a string, not " .. type(id), 2)
  end
  local entry = loaded[id]
  return entry and entry.info
end

return M,
  {
    create = create,
    run_entry = run_entry,
    init = init,
    tick = tick,
    shutdown = shutdown,
    set_setting = set_setting,
    environment = environment,
    remove = remove,
  }
