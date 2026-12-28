-- Perch test: each turn a crate is put on the ground near the worm and the worm is dropped onto it, where it rests without collecting it (the game wants an input first).
-- Odd turns the brain then plays; even turns the script asks for a flight from there. PASS = the crate is gone and the worm acted.
-- Lines start with PERCH.

local brain = require("brain")

local M = {}

M.settle = 90 -- Frames from the drop onto the crate until the turn is played.
M.above = 30  -- Pixels above the crate the worm is put.

local turn, frame, crate_at, before, move, reported, perched = 0, 0, nil, 0, nil, false, nil

function M.on_turn(worm)
    turn = turn + 1
    frame, crate_at, move, reported, perched = 0, nil, nil, false, nil
end

local function report(worm, text)
    reported = true
    local gone = #wa.crates.all() < before
    wa.log(string.format("PERCH %s: turn %d (%s), perched at %s, crate %s, %s, worm at %d,%d", gone and "PASS" or "FAIL", turn, turn % 2 == 1 and "brain" or "flight", tostring(perched),
        gone and "collected" or "NOT collected", text, math.floor(worm.x), math.floor(worm.y)))
end

function M.on_frame(worm)
    frame = frame + 1
    if frame < 40 then return end
    if crate_at == nil then
        if not nav.ready() then return end
        local spot
        for _, s in ipairs(nav.reach(worm, { seconds = 6 }).ground:spots(6)) do
            local d = math.abs(s.x - worm.x)
            if d > 40 and d < 160 and not spot and (nav.spot(s) or {}).headroom and nav.spot(s).headroom > 60 then spot = s end
        end
        if not spot then
            wa.log(string.format("PERCH turn %d: no open spot near %d,%d", turn, math.floor(worm.x), math.floor(worm.y)))
            crate_at, reported = false, true
            ai.use(worm, "skip_go")
            return
        end
        wa.crates.spawn({ x = spot.x, y = spot.y - 3, kind = "weapon", drop = "none" })
        crate_at, frame = spot, 40
        return
    end
    if crate_at == false then return end
    if frame == 70 then
        before = #wa.crates.all()
        worm:warp({ x = crate_at.x + 6, y = crate_at.y - M.above, vx = 0, vy = 0 })
        return
    end
    if frame < 70 + M.settle then return end
    if frame == 70 + M.settle then
        perched = string.format("%d,%d over the crate at %d,%d, %d crates", math.floor(worm.x), math.floor(worm.y), crate_at.x, crate_at.y, #wa.crates.all())
        if turn % 2 == 1 then brain.on_turn(worm) end
    end
    if turn % 2 == 1 then
        brain.on_frame(worm)
        if not reported and frame > 70 + M.settle + 150 then report(worm, "brain playing") end
        return
    end
    -- A flight asked for straight from the perch.
    if reported then return end
    if not move then
        if not nav.ready() then return end
        local reach = nav.reach(worm)
        local spots = reach.air:spots(16)
        local spot = spots[1] or reach.ground:spots(16)[1]
        if not spot then return report(worm, "no spot to move to") end
        move = (spots[1] and reach.air or reach.ground):move_to(spot, { free_jetpack = true })
        return
    end
    if move.running then return end
    report(worm, string.format("move %s (%s)", move.status, tostring(move.reason)))
    ai.use(worm, "skip_go")
end

return M
