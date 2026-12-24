-- Pauses that make a computer's turn read like a person's: random lengths in frames (50 a second), each given as {least, most}.

local M = {}

M.enabled = true
M.think = { 50, 100 }        -- At the start of the turn, once the nav data is ready.
M.before_action = { 20, 45 } -- At the spot, before the weapon is used.
M.after_action = { 15, 30 }  -- After the weapon is used, before the retreat; this comes out of the retreat time.
M.before_drop = { 10, 25 }   -- Hovering at a drop point, where waiting burns fuel.
M.after_drop = { 10, 20 }    -- After a drop in flight.

function M.frames(range)
    return M.enabled and wa.random(range[1], range[2]) or 0
end

-- A state that waits and then goes to `next`.
function M.state(range, next)
    return {
        enter = function(t) t.pause_left = M.frames(range) end,
        update = function(t)
            t.pause_left = t.pause_left - 1
            if t.pause_left <= 0 then return next end
        end,
    }
end

return M
