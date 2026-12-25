-- Stack test: each turn two worms are stacked and the brain then plays the turn, to see that a worm on or under another one can act.
-- The cases go round: the worm with the turn on an enemy, an enemy on it, it on a team mate, a team mate on it.
-- Lines start with STACK; the brain's own BRAIN turn lines say what the worm then did.

local worms = require("worms")
local scoring = require("scoring")
local brain = require("brain")

local M = {}

M.settle = 100 -- Frames from the warp until the brain takes the turn.
M.cases = { "on an enemy", "under an enemy", "on a team mate", "under a team mate" }

local turn, frame, other, case = 0, 0, nil, nil

local function nearest(list, to)
    local best
    for _, worm in ipairs(list) do
        if not best or scoring.distance(worm, to) < scoring.distance(best, to) then best = worm end
    end
    return best
end

function M.on_turn(worm)
    turn = turn + 1
    frame, other = 0, nil
    case = (turn - 1) % 4 + 1
end

function M.on_frame(worm)
    frame = frame + 1
    if frame == 40 then
        other = nearest(case <= 2 and worms.enemies(worm) or worms.allies(worm), worm)
        if not other then
            wa.log(string.format("STACK turn %d: no worm to stack %s", turn, M.cases[case]))
            return
        end
        local top, bottom = worm, other
        if case % 2 == 0 then top, bottom = other, worm end
        local ok = top:warp({ x = bottom.x, y = bottom.y - 20, vx = 0, vy = 0 })
        wa.log(string.format("STACK turn %d: worm %d %s (worm %d), worm %d put over worm %d at %.0f,%.0f: %s", turn, worm.id, M.cases[case], other.id, top.id, bottom.id, bottom.x,
            bottom.y, tostring(ok)))
        return
    end
    if frame < 40 + M.settle then return end
    if frame == 40 + M.settle then
        if other then
            local here = nav.ready() and nav.stand(worm)
            wa.log(string.format("STACK turn %d START: worm %d at %.0f,%.0f, worm %d at %.0f,%.0f (%.0f across, %.0f down), stand %s", turn, worm.id, worm.x, worm.y, other.id, other.x,
                other.y, other.x - worm.x, other.y - worm.y, here and string.format("%d,%d", here.x, here.y) or "nil"))
        end
        brain.on_turn(worm)
    end
    brain.on_frame(worm)
end

return M
