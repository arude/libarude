---
--- \file
--- \copyright Copyright 2026 Adrian Rudin (arude).
--- SPDX-License-Identifier: AGPL-3.0-or-later
---
--- libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
--- LICENSING.md for the alternative MIT license available by arrangement.
---
--- arude.tasks: work that waits, for time to pass or an operation to finish, without holding up anything else.
---

-- The C++ side passes the set of read-only tables, Lua's traceback, the
-- function that reports a failure, the context's clock in seconds, and the
-- ledger. It gets the scheduler back, through the prelude: run_next() and
-- next_due() for context::run_due() and next_due(), schedule() for
-- arude.timer, and create_operation() for what C++ hands scripts to await.
local frozen, traceback, report, now, ledger = ...

local M = {}

-- The scheduler: a binary heap of entries ordered by due time, then by the
-- order they were scheduled in, so entries due together run in that order.
local heap = {}
local sequence = 0

local function earlier(a, b)
  if a.due ~= b.due then
    return a.due < b.due
  end
  return a.sequence < b.sequence
end

local function push(entry)
  heap[#heap + 1] = entry
  local index = #heap
  while index > 1 do
    local parent = index // 2
    if not earlier(heap[index], heap[parent]) then
      break
    end
    heap[index], heap[parent] = heap[parent], heap[index]
    index = parent
  end
end

local function pop()
  local top = heap[1]
  local last = #heap
  heap[1] = heap[last]
  heap[last] = nil
  local index = 1
  -- Without allocating, so running out of memory cannot leave the heap half
  -- rebuilt.
  while true do
    local smallest = index
    local left, right = index * 2, index * 2 + 1
    if heap[left] and earlier(heap[left], heap[smallest]) then
      smallest = left
    end
    if heap[right] and earlier(heap[right], heap[smallest]) then
      smallest = right
    end
    if smallest == index then
      return top
    end
    heap[index], heap[smallest] = heap[smallest], heap[index]
    index = smallest
  end
end

-- Cancelled entries stay in the heap until they reach the top.
local function drop_cancelled()
  while heap[1] and heap[1].cancelled do
    pop()
  end
end

-- Schedules run() for due, in the clock's seconds. The entry it returns is
-- cancelled by setting its cancelled field.
local function schedule(due, run)
  sequence = sequence + 1
  local entry = { due = due, sequence = sequence, run = run }
  push(entry)
  return entry
end

-- Runs the earliest entry due at or before time that was scheduled before the
-- run began, so an entry that schedules another for now cannot keep a run
-- going for ever. Returns whether it ran one.
local function run_next(time, last_sequence)
  drop_cancelled()
  local top = heap[1]
  if not top or top.due > time or top.sequence > last_sequence then
    return false
  end
  pop()
  top.run()
  return true
end

-- When the earliest entry is due, or nil.
local function next_due()
  drop_cancelled()
  return heap[1] and heap[1].due
end

-- Tasks. Each is a coroutine; resuming it with anything but the wake token,
-- as a script holding coroutine.running() might, leaves it waiting.
local wake = {}
local task_state = setmetatable({}, { __mode = "k" })
local task_of_coroutine = setmetatable({}, { __mode = "k" })

local function refuse(_, key)
  error("cannot change '" .. tostring(key) .. "' in a task or an operation", 2)
end

local task_methods = {}

local task_meta = {
  __index = function(task, key)
    if key == "status" then
      return task_state[task].status
    end
    return task_methods[key]
  end,
  __newindex = refuse,
  __metatable = false,
  __name = "arude.task",
}

-- Resumes a task with the token and the values the wait ended with, unless it
-- was cancelled meanwhile.
local function resume(state, ...)
  if state.status == "cancelled" then
    return
  end
  -- The body runs under xpcall inside the coroutine, so a failure carries the
  -- task's own traceback; anything failing outside it is reported as it is.
  -- It runs as the addon that spawned it.
  local resumed, ok, err = ledger.call_as(state.owner, coroutine.resume, state.co, wake, ...)
  if not resumed then
    state.status = "failed"
    ledger.forget(state.ledger_entry)
    report("A task", ok)
  elseif coroutine.status(state.co) == "dead" then
    state.status = ok and "done" or "failed"
    ledger.forget(state.ledger_entry)
    if not ok then
      report("A task", err)
    end
  end
end

-- Suspends the running task until it is resumed with the token, and returns
-- what came with it.
-- A task that cancelled itself stays cancelled, and is never resumed.
local function suspend(state)
  if state.status ~= "cancelled" then
    state.status = "waiting"
  end
  while true do
    local results = table.pack(coroutine.yield())
    if results[1] == wake and state.status ~= "cancelled" then
      state.status = "running"
      return table.unpack(results, 2, results.n)
    end
  end
end

local function current_task(what)
  local state = task_of_coroutine[coroutine.running()]
  if not state then
    error(what .. " can only be called inside a task, started with arude.tasks.spawn", 3)
  end
  return state
end

---Stops the task where it is waiting; it does not run again. Cancelling a
---task that has finished does nothing.
function task_methods.cancel(task)
  local state = task_state[task]
  if not state then
    error("not a task; call methods with ':', as in task:cancel()", 2)
  end
  if state.status ~= "waiting" and state.status ~= "running" then
    return
  end
  state.status = "cancelled"
  ledger.forget(state.ledger_entry)
  if state.entry then
    state.entry.cancelled = true
  end
  if coroutine.status(state.co) == "suspended" then
    coroutine.close(state.co)
  end
end

---Starts a task: calls fn with the arguments in a coroutine of its own, at
---once, until it first waits. An error in it is reported, and leaves the
---task's status "failed".
---@param fn function What the task does.
---@param ... any Its arguments.
---@return arude.task
function M.spawn(fn, ...)
  if type(fn) ~= "function" then
    error("a task must be a function, not " .. type(fn), 2)
  end
  local co = coroutine.create(function(token, ...)
    assert(token == wake)
    return xpcall(fn, traceback, ...)
  end)
  local task = setmetatable({}, task_meta)
  local state = { co = co, status = "running", owner = ledger.owner() }
  state.ledger_entry = ledger.record(function()
    task_methods.cancel(task)
  end)
  task_state[task] = state
  task_of_coroutine[co] = state
  frozen[task] = true
  resume(state, ...)
  return task
end

---Waits in the running task for the given number of seconds on the context's
---clock. The other tasks and scripts carry on meanwhile.
---@param seconds number How long, from zero.
function M.wait(seconds)
  local state = current_task("arude.tasks.wait")
  if type(seconds) ~= "number" or seconds < 0 then
    error("arude.tasks.wait takes a number of seconds from zero", 2)
  end
  state.entry = schedule(now() + seconds, function()
    state.entry = nil
    resume(state)
  end)
  suspend(state)
end

-- Operations: what C++ hands scripts to await, such as the result of a bound
-- function that starts work elsewhere.
local operation_state = setmetatable({}, { __mode = "k" })

local operation_meta = {
  __index = function(operation, key)
    if key == "done" then
      return operation_state[operation].results ~= nil
    end
  end,
  __newindex = refuse,
  __metatable = false,
  __name = "arude.operation",
}

-- Makes an operation, and the function that completes it: complete(true, ...)
-- with its results, or complete(false, err) with its error. Only the first
-- completion counts.
local function create_operation()
  local operation = setmetatable({}, operation_meta)
  local state = { waiters = {} }
  operation_state[operation] = state
  frozen[operation] = true
  return operation,
    function(...)
      if state.results then
        return
      end
      state.results = table.pack(...)
      local waiters = state.waiters
      state.waiters = {}
      for _, waiter in ipairs(waiters) do
        if waiter.status == "waiting" then
          resume(waiter, table.unpack(state.results, 1, state.results.n))
        end
      end
    end
end

-- Hands a completed operation's results to the task, or raises its error.
local function finish(ok, ...)
  if not ok then
    error((...), 0)
  end
  return ...
end

---Waits in the running task until an operation finishes, and returns its
---results, or raises its error, which pcall catches. An operation that has
---already finished returns at once.
---@param operation arude.operation What to wait for.
---@return any ...
function M.await(operation)
  local state = current_task("arude.tasks.await")
  local operation_data = operation_state[operation]
  if not operation_data then
    error("arude.tasks.await takes an operation, which bound functions return", 2)
  end
  if operation_data.results then
    return finish(table.unpack(operation_data.results, 1, operation_data.results.n))
  end
  operation_data.waiters[#operation_data.waiters + 1] = state
  return finish(suspend(state))
end

local scheduler = {
  schedule = schedule,
  run_next = run_next,
  next_due = next_due,
  sequence = function()
    return sequence
  end,
  create_operation = create_operation,
}

return M, scheduler
