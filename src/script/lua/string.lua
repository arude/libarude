---
--- \file
--- \copyright Copyright 2026 Adrian Rudin (arude).
--- SPDX-License-Identifier: AGPL-3.0-or-later
---
--- libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
--- LICENSING.md for the alternative MIT license available by arrangement.
---
--- arude.string: what Lua's string library leaves every script to write.
---

local M = {}

---Splits a string at every occurrence of a separator, which is plain text, not
---a pattern. Empty fields are kept: split("a,,b", ",") is {"a", "", "b"}.
---@param s string
---@param separator string Not empty.
---@return string[]
function M.split(s, separator)
  if separator == "" then
    error("the separator must not be empty", 2)
  end
  local result = {}
  local start = 1
  while true do
    local first, last = string.find(s, separator, start, true)
    if not first then
      result[#result + 1] = string.sub(s, start)
      return result
    end
    result[#result + 1] = string.sub(s, start, first - 1)
    start = last + 1
  end
end

---Joins values into one string, each written as tostring() writes it.
---@param list any[]
---@param separator? string Empty if not given.
---@return string
function M.join(list, separator)
  local parts = {}
  for index, item in ipairs(list) do
    parts[index] = tostring(item)
  end
  return table.concat(parts, separator or "")
end

---Removes white space from both ends.
---@param s string
---@return string
function M.trim(s)
  return (string.match(s, "^%s*(.-)%s*$"))
end

---Whether s begins with prefix.
---@param s string
---@param prefix string
---@return boolean
function M.starts_with(s, prefix)
  return string.sub(s, 1, #prefix) == prefix
end

---Whether s ends with suffix.
---@param s string
---@param suffix string
---@return boolean
function M.ends_with(s, suffix)
  return suffix == "" or string.sub(s, -#suffix) == suffix
end

return M
