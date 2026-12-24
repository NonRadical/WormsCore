-- Overlap test: each turn a team mate is put on top of the worm, which then tries to move away, to see what the game lets overlapping worms do.
-- Lines start with OVERLAP.

local worms = require("worms")

local M = {}

local turn, frame, move, from, reported = 0, 0, nil, nil, false

function M.on_turn(worm)
    turn = turn + 1
    frame, move, reported = 0, nil, false
end

function M.on_frame(worm)
    frame = frame + 1
    if frame == 40 then
        local ally = worms.allies(worm)[1]
        if ally then
            local ok = ally:warp({ x = worm.x + (turn % 3 - 1) * 3, y = worm.y, vx = 0, vy = 0 })
            wa.log(string.format("OVERLAP turn %d: worm %d at %.0f,%.0f, ally %d warped on it (offset %d): %s", turn, worm.id, worm.x, worm.y, ally.id, (turn % 3 - 1) * 3, tostring(ok)))
        end
        return
    end
    if frame < 120 or not nav.ready() then return end
    if not move then
        local reach = nav.reach(worm)
        local best
        for _, spot in ipairs(reach.ground:spots(12)) do
            local d = math.abs(spot.x - worm.x)
            if d > 40 and (not best or (spot.frames or 0) < (best.frames or 0)) then best = spot end
        end
        if not best then
            wa.log(string.format("OVERLAP turn %d: no spot to go to (%d areas)", turn, #reach.ground:areas()))
            move = false
            return
        end
        from = { x = worm.x, y = worm.y }
        local route = reach.ground:route(best)
        local kinds = {}
        for _, step in ipairs(route or {}) do kinds[#kinds + 1] = tostring(step.kind) end
        move = reach.ground:move_to(best)
        wa.log(string.format("OVERLAP turn %d: going to %d,%d by %s", turn, best.x, best.y, table.concat(kinds, " ")))
        return
    end
    if move and not move.running and not reported then
        reported = true
        wa.log(string.format("OVERLAP turn %d RESULT: move %s (%s), replans %s, worm went %.0f px", turn, move.status, tostring(move.reason), tostring(move.replans), math.abs(worm.x - from.x)))
        ai.use(worm, "skip_go")
    end
end

return M
