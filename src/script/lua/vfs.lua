---
--- \file
--- \copyright Copyright 2026 Adrian Rudin (arude).
--- SPDX-License-Identifier: AGPL-3.0-or-later
---
--- libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
--- LICENSING.md for the alternative MIT license available by arrangement.
---
--- arude.vfs: files by virtual path, a mount's name and a path inside it, as in "data:/notes/today.txt".
---
--- Reads and writes run at once, on the scripts' thread, so each moves at most
--- 1 MiB. A failure returns nil and an arude.error, whose code says what went
--- wrong: not_found, read_only, invalid_path, over_quota, too_large or
--- io_error. A path that breaks the rules, or names a mount the script cannot
--- reach, is a mistake in the script and raises an error instead. Paths use
--- "/", never "..", and letters' case matters; a writable mount refuses a
--- name that differs only in case from one already there.
---

-- The prelude passes the functions over the files, made in C++, and error and
-- type as they were before any script ran.
local functions, error, type = ...

local M = {}

-- Each of these raises its error in the caller of the function of M that
-- called it, so none of M's functions may call one as a tail call, which
-- would take the function's own level away. A function of M returns its
-- result alone, or nil and the problem.

local function check_path(name, path)
  if type(path) ~= "string" then
    error("arude.vfs." .. name .. " takes a path as a string, not " .. type(path), 3)
  end
end

local function check_data(name, data)
  if type(data) ~= "string" then
    error("arude.vfs." .. name .. " writes a string, not " .. type(data), 3)
  end
end

-- Passes on what one of the functions returned, raising the problem of a path
-- that cannot be used, the only one that is a plain string rather than an
-- arude.error.
local function settle(result, problem)
  if type(problem) == "string" then
    error(problem, 3)
  end
  return result, problem
end

---Reads a whole file.
---@param path string
---@return string? bytes The file's bytes.
---@return arude.error? problem
function M.read(path)
  check_path("read", path)
  local bytes, problem = settle(functions.read(path))
  if problem then
    return nil, problem
  end
  return bytes
end

---Writes a file, replacing what it held, and makes the folders it is in. A
---reader sees the old file or the new one, never half of one.
---@param path string
---@param data string The bytes.
---@return true? ok
---@return arude.error? problem
function M.write(path, data)
  check_path("write", path)
  check_data("write", data)
  local ok, problem = settle(functions.write(path, data))
  if problem then
    return nil, problem
  end
  return ok
end

---Adds to the end of a file, making it and its folders if need be.
---@param path string
---@param data string The bytes.
---@return true? ok
---@return arude.error? problem
function M.append(path, data)
  check_path("append", path)
  check_data("append", data)
  local ok, problem = settle(functions.append(path, data))
  if problem then
    return nil, problem
  end
  return ok
end

---Lists a folder, ordered by name. A mount's name with ":/" alone lists its
---top.
---@param path string
---@return arude.vfs_entry[]? entries
---@return arude.error? problem
function M.list(path)
  check_path("list", path)
  local entries, problem = settle(functions.list(path))
  if problem then
    return nil, problem
  end
  return entries
end

---Says what is at a path. A mount's name with ":/" alone is its top.
---@param path string
---@return arude.vfs_info? info
---@return arude.error? problem
function M.info(path)
  check_path("info", path)
  local info, problem = settle(functions.info(path))
  if problem then
    return nil, problem
  end
  return info
end

---Says whether anything is at a path that the script may reach.
---@param path string
---@return boolean
function M.exists(path)
  check_path("exists", path)
  local info = settle(functions.info(path))
  return info ~= nil
end

---Removes a file, or a folder that is empty.
---@param path string
---@return true? ok
---@return arude.error? problem
function M.remove(path)
  check_path("remove", path)
  local ok, problem = settle(functions.remove(path))
  if problem then
    return nil, problem
  end
  return ok
end

return M
