-- Crate test: each turn a crate is put on the worm's way and the worm walks into it, to see when the game lets it be collected.
-- On odd turns the walk is just held; on even turns a blocked walk is let go for a few frames and started again.
-- Lines start with CRATE.

local M = {}

local turn, frame, move, target, crate_at, blocked, last_x, paused, reported, before, taken_at = 0, 0, nil, nil, nil, 0, nil, 0, false, 0, nil

function M.on_turn(worm)
    turn = turn + 1
    frame, move, target, crate_at, blocked, last_x, paused, reported, taken_at = 0, nil, nil, nil, 0, nil, 0, false, nil
end

local function walk_only(reach, spot)
    for _, step in ipairs(reach.ground:route(spot) or {}) do
        if step.kind ~= "walk" then return false end
    end
    return true
end

function M.on_frame(worm)
    frame = frame + 1
    if frame < 40 or not nav.ready() then return end
    if not target then
        local reach = nav.reach(worm)
        local mid
        for _, spot in ipairs(reach.ground:spots(6)) do
            local d = math.abs(spot.x - worm.x)
            if d > 45 and d < 200 and math.abs(spot.y - worm.y) < 70 and walk_only(reach, spot) and not target then target = spot end
        end
        if target then
            for _, spot in ipairs(reach.ground:spots(3)) do
                local d = (spot.x - worm.x) * (target.x > worm.x and 1 or -1)
                if d > 22 and d < 40 and math.abs(spot.y - worm.y) < 40 and walk_only(reach, spot) then mid = spot end
            end
        end
        if not target or not mid then
            wa.log(string.format("CRATE turn %d: no walk to test from %d,%d", turn, math.floor(worm.x), math.floor(worm.y)))
            target = false
            ai.use(worm, "skip_go")
            return
        end
        before = #wa.crates.all()
        wa.crates.spawn({ x = mid.x, y = mid.y - 3, kind = "health", health = 25, drop = "none" })
        crate_at = mid
        wa.log(string.format("CRATE turn %d: worm at %d,%d, crate at %d,%d, going to %d,%d (%s)", turn, math.floor(worm.x), math.floor(worm.y), mid.x, mid.y - 3, target.x, target.y,
            turn % 2 == 1 and "key held" or "let go when blocked"))
        return
    end
    if target == false or reported then return end
    if frame < 60 then return end
    if not taken_at and #wa.crates.all() <= before then
        taken_at = frame
        wa.log(string.format("CRATE turn %d: collected at frame %d with the worm at %.1f,%.1f, %d frames blocked", turn, frame, worm.x, worm.y, blocked))
    end
    if paused > 0 then
        paused = paused - 1
        if paused > 0 then return end
        move = nil
    end
    if not move then
        move = nav.reach(worm).ground:move_to(target)
        return
    end
    blocked = (last_x == math.floor(worm.x)) and blocked + 1 or 0
    last_x = math.floor(worm.x)
    if turn % 2 == 0 and move.running and blocked == 12 then
        move:cancel()
        paused = 6
        wa.log(string.format("CRATE turn %d: blocked at %.1f,%.1f, keys let go", turn, worm.x, worm.y))
        return
    end
    if not move.running then
        reported = true
        wa.log(string.format("CRATE turn %d RESULT: move %s (%s), crate %s, worm at %d,%d", turn, move.status, tostring(move.reason), taken_at and "collected" or "NOT collected", math.floor(worm.x), math.floor(worm.y)))
        ai.use(worm, "skip_go")
    end
end

return M
