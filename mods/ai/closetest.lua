-- Close-range attack test: each turn the nearest enemy is put on level ground a set distance from the worm, then the brain plays with nothing but the close-range attacks and the moves.
-- Lines start with CLOSE.

local worms = require("worms")
local scoring = require("scoring")
local brain = require("brain")

local M = {}

M.settle = 100 -- Frames from the warp until the brain takes the turn.
M.gaps = { 16, 30, 50, 70, 100, 24, 40 }

local turn, frame, placed, started = 0, 0, nil, false

-- Level ground a gap away on one side: the standing position there, or nil.
local function place(worm, facing, gap)
    local want = math.floor(worm.x) + facing * gap
    local spot = nav.stand({ x = want, y = math.floor(worm.y) })
    if spot and math.abs(spot.y - worm.y) <= 6 and math.abs(spot.x - want) <= 2 then return spot end
    return nil
end

function M.on_turn(worm)
    turn = turn + 1
    frame, placed, started = 0, nil, false
end

function M.on_frame(worm)
    frame = frame + 1
    if frame < 40 then return end
    if not placed then
        if not nav.ready() then return end
        placed = frame
        local enemy
        for _, other in ipairs(worms.enemies(worm)) do
            if not enemy or scoring.distance(other, worm) < scoring.distance(enemy, worm) then enemy = other end
        end
        local gap = M.gaps[(turn - 1) % #M.gaps + 1]
        local spot = enemy and (place(worm, 1, gap) or place(worm, -1, gap))
        if spot then enemy:warp({ x = spot.x, y = spot.y, vx = 0, vy = 0 }) end
        wa.log(string.format("CLOSE turn %d: worm %d at %d,%d, %s", turn, worm.id, math.floor(worm.x), math.floor(worm.y),
            spot and string.format("worm %d put %d px off at %d,%d (health %d)", enemy.id, gap, spot.x, spot.y, enemy.hp) or "no level ground " .. gap .. " px off"))
        return
    end
    if frame < placed + M.settle then return end
    if not started then
        started = true
        brain.on_turn(worm)
    end
    brain.on_frame(worm)
end

return M
