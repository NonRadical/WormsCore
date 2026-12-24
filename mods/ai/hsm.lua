-- A small hierarchical state machine, polled once a frame.
-- A state is a table {parent =, initial =, enter =, update =, exit =}; every handler gets the shared context.
-- update may return the name of the state to go to: a sibling's short name, or any state's full name.

local Machine = {}
Machine.__index = Machine

local M = {}

-- `states` maps names to states; `log` (optional) is told of every change of state.
function M.new(states, context, log)
    return setmetatable({ states = states, context = context, log = log, path = {} }, Machine)
end

-- The chain of names from the outermost state down to `name`.
local function chain(states, name)
    local list = {}
    while name do
        assert(states[name], "no state called " .. tostring(name))
        table.insert(list, 1, name)
        name = states[name].parent
    end
    return list
end

-- A name as written in a state: a sibling of `from` first, then a full name.
function Machine:resolve(name, from)
    local parent = from and self.states[from].parent
    local sibling = parent and (parent .. "." .. name)
    if sibling and self.states[sibling] then return sibling end
    return name
end

-- Leaves the states that are not part of the way to `name`, then enters the rest, down to the innermost initial state.
function Machine:go(name)
    while self.states[name].initial do name = self.states[name].initial end
    local to, keep = chain(self.states, name), 0
    while self.path[keep + 1] and self.path[keep + 1] == to[keep + 1] do keep = keep + 1 end
    for i = #self.path, keep + 1, -1 do
        local state = self.states[self.path[i]]
        self.path[i] = nil
        if state.exit then state.exit(self.context) end
    end
    if self.log then self.log(name) end
    for i = keep + 1, #to do
        self.path[i] = to[i]
        local state = self.states[to[i]]
        if state.enter then state.enter(self.context) end
    end
end

-- The innermost state the machine is in.
function Machine:current() return self.path[#self.path] end

-- Whether the machine is in a state or in one inside it.
function Machine:is_in(name)
    for _, at in ipairs(self.path) do
        if at == name then return true end
    end
    return false
end

-- Runs update from the outermost state inward; the first one that names a state ends the frame with that change.
function Machine:update()
    for i = 1, #self.path do
        local name = self.path[i]
        local state = self.states[name]
        local to = state.update and state.update(self.context)
        if to then return self:go(self:resolve(to, name)) end
    end
end

return M
