-- Drum jump test: each turn the worm is put where a jump ends on top of an oil drum and takes it.
-- Lines start with DRUM; "DRUM PASS" means the worm stands on the drum without planning again.

local M = {}

M.per_frame = 6  -- Places looked at in one frame.
M.around = 120   -- Pixels to either side of a drum where a take-off is looked for.
M.step = 8
M.on_top = 8     -- Pixels from the drum's top the worm must end.

local turn, wait, phase, move, active = 0, 0, "look", nil, nil
local places, at, top, tried, passed = nil, 0, nil, 0, 0
local jumps = { jump = true, high_jump = true, backflip = true }

local function finished(m)
    local off = math.abs(active.x - top.x) + math.abs(active.y - top.y)
    local ok = m.status == "done" and m.replans == 0 and off <= M.on_top
    if ok then passed = passed + 1 end
    wa.log(string.format("DRUM %s: turn %d, move %s%s, %d plans again, worm at %d,%d, drum top %d,%d (%d px off), %d of %d so far", ok and "PASS" or "FAIL", turn, m.status,
        m.reason and (" (" .. m.reason .. ")") or "", m.replans, math.floor(active.x), math.floor(active.y), top.x, top.y, math.floor(off), passed, tried))
    wait = 60
end

function M.on_turn(worm)
    turn = turn + 1
    active, wait, phase, move, places, at = worm, 80, "look", nil, nil, 0
end

function M.on_frame(worm)
    if wait > 0 then
        wait = wait - 1
        return
    end
    if phase == "look" then
        if not nav.ready() then return end
        if not places then
            -- Every drum's top with the places round it, starting at a different drum each turn.
            places = {}
            local drums = wa.oil.all()
            for n = 1, #drums do
                local drum = drums[(n + turn - 1) % #drums + 1]
                local on = nav.spot({ x = math.floor(drum.x), y = math.floor(drum.y) - 30 })
                if on and math.abs(on.x - drum.x) <= 4 and on.y < drum.y then
                    for dx = -M.around, M.around, M.step do
                        for dy = -80, 80, 40 do places[#places + 1] = { x = on.x + dx, y = on.y + dy, top = on } end
                    end
                end
            end
            wa.log(string.format("DRUM turn %d: %d drums, %d places to look at", turn, #drums, #places))
        end
        for _ = 1, M.per_frame do
            at = at + 1
            local place = places[at]
            if not place then
                wa.log(string.format("DRUM SKIP: turn %d, no jump onto a drum found", turn))
                phase = "done"
                ai.use(worm, "skip_go")
                return
            end
            local here = nav.spot(place)
            if here and not here.wet and not here.hazard and math.abs(here.x - place.top.x) > 12 then
                local route = nav.reach(here, { seconds = 8 }).ground:route(place.top)
                local last = route and route[#route]
                if last and jumps[last.kind] and #route <= 2 then
                    top = place.top
                    wa.log(string.format("DRUM start: turn %d, worm put at %d,%d, %s onto the drum top %d,%d", turn, here.x, here.y, last.kind, top.x, top.y))
                    worm:warp({ x = here.x, y = here.y, vx = 0, vy = 0 })
                    phase, wait = "go", 60
                    return
                end
            end
        end
        return
    end
    if phase == "go" then
        if not nav.ready() then return end
        phase, tried = "moving", tried + 1
        move = nav.reach(worm, { seconds = 10 }).ground:move_to(top, { within = 2, on_done = finished })
        return
    end
    if phase == "moving" and move and move.status ~= "running" then
        phase = "done"
        ai.use(worm, "skip_go")
    end
end

return M
