---
--- \file
--- \copyright Copyright 2026 Adrian Rudin (arude).
--- SPDX-License-Identifier: AGPL-3.0-or-later
---
--- libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
--- LICENSING.md for the alternative MIT license available by arrangement.
---
--- arude.table: copying, comparing, merging and protecting tables.
---

-- The set of read-only proxies, which the prelude shares with its guarded
-- rawset() so that rawset() cannot write past one.
local frozen = ...

local M = {}

-- The order keys() returns them in: numbers by value, then strings, then
-- everything else by type and description, as arude.inspect orders them.
local function key_order(a, b)
  local type_a, type_b = type(a), type(b)
  local rank_a = type_a == "number" and 0 or type_a == "string" and 1 or 2
  local rank_b = type_b == "number" and 0 or type_b == "string" and 1 or 2
  if rank_a ~= rank_b then
    return rank_a < rank_b
  end
  if rank_a == 2 then
    return tostring(a) < tostring(b)
  end
  return a < b
end

local function copy(value, copies)
  if type(value) ~= "table" then
    return value
  end
  if copies[value] then
    return copies[value]
  end
  local result = {}
  copies[value] = result
  for key, item in pairs(value) do
    result[copy(key, copies)] = copy(item, copies)
  end
  local meta = getmetatable(value)
  if type(meta) == "table" then
    setmetatable(result, meta)
  end
  return result
end

---Copies a value and every table it holds, keeping shared and cyclic tables
---shared and cyclic in the copy. Metatables are shared, not copied.
---@generic T
---@param value T
---@return T
function M.deep_copy(value)
  return copy(value, {})
end

local function compare(a, b, path, differences)
  if a == b then
    return
  end
  if type(a) ~= "table" or type(b) ~= "table" then
    differences[#differences + 1] = string.format("%s: %s ~= %s", path, tostring(a), tostring(b))
    return
  end
  for key, item in pairs(a) do
    local where = path .. "." .. tostring(key)
    if b[key] == nil then
      differences[#differences + 1] = where .. ": missing on the right"
    else
      compare(item, b[key], where, differences)
    end
  end
  for key in pairs(b) do
    if a[key] == nil then
      differences[#differences + 1] = path .. "." .. tostring(key) .. ": missing on the left"
    end
  end
end

---Compares two values, tables by content, and says where they differ.
---@param a any
---@param b any
---@return string[] differences One line per difference, naming its path; empty if equal.
function M.deep_compare(a, b)
  local differences = {}
  compare(a, b, "", differences)
  table.sort(differences)
  return differences
end

---Copies every field of source into target, replacing what is there.
---@param target table
---@param source table
---@return table target
function M.merge(target, source)
  for key, item in pairs(source) do
    target[key] = item
  end
  return target
end

---The keys of a table, in a fixed order: numbers, then strings, then the rest.
---@param t table
---@return any[]
function M.keys(t)
  local result = {}
  for key in pairs(t) do
    result[#result + 1] = key
  end
  table.sort(result, key_order)
  return result
end

---The values of a table, in the order keys() gives their keys.
---@param t table
---@return any[]
function M.values(t)
  local result = {}
  for index, key in ipairs(M.keys(t)) do
    result[index] = t[key]
  end
  return result
end

---A view of t whose existing fields can be changed but to which nothing can
---be added, so that a misspelt name is an error instead of a new field.
---@param t table
---@return table
function M.lock(t)
  local proxy = setmetatable({}, {
    __index = t,
    __newindex = function(_, key, item)
      if t[key] == nil then
        error("cannot add '" .. tostring(key) .. "' to a locked table", 2)
      end
      t[key] = item
    end,
    __pairs = function()
      return next, t, nil
    end,
    __len = function()
      return #t
    end,
    __metatable = "locked",
  })
  frozen[proxy] = true
  return proxy
end

---A view of t that cannot be changed at all, not even through rawset(). The
---tables t holds are not protected by this; protect them too where it matters.
---@param t table
---@return table
function M.readonly(t)
  local proxy = setmetatable({}, {
    __index = t,
    __newindex = function(_, key)
      error("cannot change '" .. tostring(key) .. "' in a read-only table", 2)
    end,
    __pairs = function()
      return next, t, nil
    end,
    __len = function()
      return #t
    end,
    __metatable = "read-only",
  })
  frozen[proxy] = true
  return proxy
end

return M
