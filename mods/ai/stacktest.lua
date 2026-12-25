-- Stack test: each turn the worm is put on top of the nearest enemy, and what the navigation data gives it there is logged.
-- Lines start with STACK.

local worms = require("worms")
local scoring = require("scoring")

local M = {}

local turn, frame, done = 0, 0, false

function M.on_turn(worm)
    turn = turn + 1
    frame, done = 0, false
end

function M.on_frame(worm)
    frame = frame + 1
    if frame == 40 then
        local under
        for _, enemy in ipairs(worms.enemies(worm)) do
            if not under or scoring.distance(enemy, worm) < scoring.distance(under, worm) then under = enemy end
        end
        if under then
            local ok = worm:warp({ x = under.x + (turn % 3 - 1) * 2, y = under.y - 20, vx = 0, vy = 0 })
            wa.log(string.format("STACK turn %d: worm %d warped over worm %d at %.0f,%.0f: %s", turn, worm.id, under.id, under.x, under.y, tostring(ok)))
        end
        return
    end
    if frame < 140 or done or not nav.ready() then return end
    done = true
    local here = nav.stand(worm)
    local reach = nav.reach(worm)
    local spots = reach.ground:spots(12)
    local near, away = nav.obstacle_near(worm, "worm")
    wa.log(string.format("STACK turn %d RESULT: worm at %.1f,%.1f, nearest worm obstacle %s, stand %s, %d ground spots in %d areas, air %s", turn, worm.x, worm.y,
        near and string.format("%d,%d (%d px, box %d,%d to %d,%d)", near.x, near.y, math.floor(away), near.left, near.top, near.right, near.bottom) or "none",
        here and string.format("%d,%d", here.x, here.y) or "nil", #spots, #reach.ground:areas(), tostring(reach:has_air())))
    ai.use(worm, "skip_go")
end

return M
