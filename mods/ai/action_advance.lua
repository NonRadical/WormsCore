-- Action "advance": with nothing better to do, walk nearer to an enemy and plan the rest of the turn again from there.
-- An action is a module with usable(turn) and evaluator(turn).
-- An evaluator has evaluate(), which returns a score from 0 to 1 and keeps the best plan it found in `plan`, and build(), which makes the execute states from that plan.

local scoring = require("scoring")

local M = { name = "advance" }

M.time_share = 0.45  -- Part of the turn time left that the walk may take, so there is time to act after it.
M.keep_away = 90     -- Pixels from an enemy the worm does not go nearer than.
M.min_gain = 40      -- Pixels nearer the walk must bring the worm to be worth it.
M.sight_bonus = 60   -- A spot an enemy is seen from counts as this many pixels nearer: shots are likelier from there.
M.spot_step = 12
M.danger_cost = 200  -- A spot right at a dangerous ledge, by the water, beside a drum or mine or on a team mate counts as this many pixels further.
M.too_risky = 0.5    -- A spot at least this dangerous is not walked to, unless the worm stands somewhere as bad.

-- Once a turn: the turn is planned again after the walk, and that plan may not be another walk.
function M.usable(turn)
    if turn.advanced then return false, "already moved this turn" end
    return true
end

local function nearest(spot, enemies)
    local best, who
    for _, enemy in ipairs(enemies) do
        local d = scoring.distance(spot, enemy)
        if not best or d < best then best, who = d, enemy end
    end
    return best, who
end

function M.evaluator(turn)
    local E = { plan = nil, note = "" }

    function E:evaluate()
        local worm = turn.worm
        local from = nearest(worm, turn.enemies)
        if not from then
            self.note = "no enemy"
            return 0
        end
        local reach = nav.reach(worm, { seconds = ai.turn_status():time_remaining() * M.time_share })
        local best, best_cost
        local here = scoring.danger(worm)
        for _, spot in ipairs(reach.ground:spots(M.spot_step)) do
            local d, enemy = nearest(spot, turn.enemies)
            local danger = scoring.danger(spot)
            if d >= M.keep_away and (danger < M.too_risky or danger <= here) then
                local cost = d - (nav.sees(enemy, spot) and M.sight_bonus or 0) + M.danger_cost * danger
                if not best_cost or cost < best_cost then best, best_cost = spot, cost end
            end
        end
        local gain = best and from - best_cost or 0
        if gain < M.min_gain then
            self.note = string.format("no spot within reach is %d px nearer to an enemy", M.min_gain)
            return 0
        end
        self.plan = { reach = reach, spot = best }
        self.note = string.format("walk to %d,%d (%d frames), %d px nearer to an enemy", best.x, best.y, best.frames or 0, math.floor(gain))
        return scoring.clamp(0.3 + 0.7 * gain / from)
    end

    function E:build()
        local plan = self.plan
        return {
            initial = "go",
            states = {
                -- Walks there, then the turn is planned again with the time that is left.
                go = {
                    enter = function(t)
                        t.advanced = true
                        plan.move = plan.reach.ground:move_to(plan.spot)
                    end,
                    update = function(t)
                        if plan.move.running then return end
                        t.note = string.format("advanced to %d,%d (move %s)", math.floor(t.worm.x), math.floor(t.worm.y), plan.move.status)
                        return "await_ready"
                    end,
                },
            },
        }
    end

    return E
end

return M
