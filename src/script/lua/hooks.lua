---
--- \file
--- \copyright Copyright 2026 Adrian Rudin (arude).
--- SPDX-License-Identifier: AGPL-3.0-or-later
---
--- libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
--- LICENSING.md for the alternative MIT license available by arrangement.
---
--- arude.hooks: run code before or after a script's function, or around it, without replacing it for good.
---

-- The C++ side passes, through the prelude, the set of read-only tables,
-- the function that reports a failure, and the ledger.
local frozen, report, ledger = ...

local M = {}

-- The chains, by table and then by name. A chain holds the function it
-- replaced, the function standing in for it, and its hooks of each kind,
-- each kept as an entry of its function and the addon that added it.
-- The lists are never changed in place, only replaced, so a call that is
-- running keeps the hooks it started with.
local chains = setmetatable({}, { __mode = "k" })

local hook_state = setmetatable({}, { __mode = "k" })

local hook_methods = {}

local hook_meta = {
  __index = function(hook, key)
    if key == "active" then
      return hook_state[hook].chain ~= nil
    end
    return hook_methods[key]
  end,
  __newindex = function(_, key)
    error("cannot change '" .. tostring(key) .. "' in a hook", 2)
  end,
  __metatable = false,
  __name = "arude.hook",
}

-- Copies a list without one entry, or with one more at the end.
local function without(list, entry)
  local copy = {}
  for _, each in ipairs(list) do
    if each ~= entry then
      copy[#copy + 1] = each
    end
  end
  return copy
end

local function with(list, entry)
  local copy = table.move(list, 1, #list, 1, {})
  copy[#copy + 1] = entry
  return copy
end

-- Calls a pre- or post-hook as the addon that added it; one that fails is
-- reported, and the call goes on.
local function run_aside(chain, entry, ...)
  local ok, err = ledger.xpcall_as(entry.owner, entry.fn, ...)
  if not ok then
    report("A hook on " .. chain.name, err)
  end
end

-- Calls the wrappers from the last added inwards, each given the next as
-- super, and the original function inside them all. A wrapper stands in for
-- the function, so it runs as whoever called it.
local function call_wrapped(chain, wraps, index, ...)
  if index == 0 then
    return chain.original(...)
  end
  return wraps[index].fn(function(...)
    return call_wrapped(chain, wraps, index - 1, ...)
  end, ...)
end

local function dispatch(chain, ...)
  local pres, wraps, posts = chain.pres, chain.wraps, chain.posts
  for _, entry in ipairs(pres) do
    run_aside(chain, entry, ...)
  end
  local results = table.pack(call_wrapped(chain, wraps, #wraps, ...))
  for _, entry in ipairs(posts) do
    run_aside(chain, entry, ...)
  end
  return table.unpack(results, 1, results.n)
end

-- The chain on target[name], made if the function there is not one already.
-- A function put there since the chain was made starts a new one around it.
-- Errors name the script's line: the public functions tail-call add(), so
-- the script is add()'s caller.
local function chain_of(what, target, name)
  if type(target) ~= "table" then
    error(what .. " takes a table, not " .. type(target), 3)
  end
  if type(name) ~= "string" then
    error(what .. " takes the function's name as a string, not " .. type(name), 3)
  end
  if frozen[target] then
    error(what .. " cannot hook into a read-only table, such as a module the host or arude provides", 3)
  end
  local current = target[name]
  local by_name = chains[target]
  local chain = by_name and by_name[name]
  if chain and chain.dispatcher == current then
    return chain
  end
  if type(current) ~= "function" then
    error(what .. " needs a function at '" .. name .. "', not " .. type(current), 3)
  end
  chain = { name = name, original = current, pres = {}, wraps = {}, posts = {} }
  chain.dispatcher = function(...)
    return dispatch(chain, ...)
  end
  if not by_name then
    by_name = {}
    chains[target] = by_name
  end
  by_name[name] = chain
  target[name] = chain.dispatcher
  return chain
end

local function add(what, kind, target, name, fn)
  local chain = chain_of(what, target, name)
  if type(fn) ~= "function" then
    error(what .. " takes a function as the hook, not " .. type(fn), 2)
  end
  local entry = { fn = fn, owner = ledger.owner() }
  chain[kind] = with(chain[kind], entry)
  local hook = setmetatable({}, hook_meta)
  local state = { chain = chain, target = target, kind = kind, entry = entry }
  state.ledger_entry = ledger.record(function()
    hook_methods.remove(hook)
  end)
  hook_state[hook] = state
  frozen[hook] = true
  return hook
end

---Removes the hook; once the last is gone, the function it hooked is put
---back. Removing twice does nothing.
function hook_methods.remove(hook)
  local state = hook_state[hook]
  if not state then
    error("not a hook; call methods with ':', as in hook:remove()", 2)
  end
  local chain = state.chain
  if not chain then
    return
  end
  state.chain = nil
  ledger.forget(state.ledger_entry)
  chain[state.kind] = without(chain[state.kind], state.entry)
  if #chain.pres + #chain.wraps + #chain.posts == 0 and state.target[chain.name] == chain.dispatcher then
    state.target[chain.name] = chain.original
    chains[state.target][chain.name] = nil
  end
end

---Calls fn with a function's arguments each time before it runs. An error in
---fn is reported, and the function runs anyway.
---@param target table The table holding the function.
---@param name string The function's name in it.
---@param fn function What to call.
---@return arude.hook
function M.pre(target, name, fn)
  return add("arude.hooks.pre", "pres", target, name, fn)
end

---Calls fn with a function's arguments each time after it returned, and
---leaves what it returned alone. An error in fn is reported.
---@param target table The table holding the function.
---@param name string The function's name in it.
---@param fn function What to call.
---@return arude.hook
function M.post(target, name, fn)
  return add("arude.hooks.post", "posts", target, name, fn)
end

---Puts fn in a function's place: it is called as fn(super, ...) and what it
---returns is the call's result, where super calls what was there before.
---The wrapper added last is called first.
---@param target table The table holding the function.
---@param name string The function's name in it.
---@param fn fun(super:function,...):any What to call instead.
---@return arude.hook
function M.wrap(target, name, fn)
  return add("arude.hooks.wrap", "wraps", target, name, fn)
end

return M
