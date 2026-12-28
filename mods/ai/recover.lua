-- What a turn does when an action's move fails: with time on the clock the turn is planned again without that action, with little left the worm tries to get to cover.
-- An action's states return recover.failed(turn, name, text) where they would have ended the turn.

local M = {}

M.plan_over = 5 -- Seconds left on the clock above which the turn is planned again.
M.plans = 3     -- Times a turn is planned again this way.
-- A move that ended for one of these reasons leaves nothing to try.
M.final = { turn_over = true, hurt = true }

-- The next state after a failed move: `name` is the action, `text` what went wrong, `move` the move's handle when there is one.
function M.failed(t, name, text, move)
    t.result = text
    local status = ai.turn_status()
    if move and M.final[tostring(move.reason)] then return "finish" end
    local left = status:time_remaining() or 0
    if not status:is_in_retreat_time() and left > M.plan_over and (t.recovered or 0) < M.plans then
        t.recovered = (t.recovered or 0) + 1
        t.gave_up = t.gave_up or {}
        t.gave_up[name] = true
        t.note = string.format("%s: %s, with %.1f s left", name, text, left)
        wa.log(string.format("BRAIN turn %d: %s, planning again without it", t.number or 0, t.note))
        return "await_ready"
    end
    return "fall_back"
end

return M
