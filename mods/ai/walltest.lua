-- Take-off test: each turn the worm is put on ground with land right over its head and flies from there.
-- Such a worm cannot rise straight up, so the flight starts a little to the side. Lines start with WALL; "WALL PASS" means it landed on the spot.

local M = {}

M.per_frame = 30 -- Places looked at in one frame.
M.step_x, M.step_y = 16, 40

local turn, wait, phase, move, active = 0, 0, "look", nil, nil
local at, tried, passed, looked = 0, 0, 0, 0
local used = {} -- Places already flown from: each turn takes a new one.

local function fresh(here)
    for _, old in ipairs(used) do
        if math.abs(old.x - here.x) + math.abs(old.y - here.y) < 80 then return false end
    end
    return true
end

-- Whether land sits within a few pixels over a worm standing at a place.
local function roofed(here)
    for up = 9, 18 do
        if nav.solid(here.x - 4, here.y - up) or nav.solid(here.x, here.y - up) or nav.solid(here.x + 4, here.y - up) then return true end
    end
    return false
end

local function finished(m)
    local ok = m.status == "done"
    if ok then passed = passed + 1 end
    wa.log(string.format("WALL %s: turn %d, move %s%s, %d plans again, %d frames, fuel %.1f, worm at %d,%d, %d of %d so far", ok and "PASS" or "FAIL", turn, m.status,
        m.reason and (" (" .. m.reason .. ")") or "", m.replans, m.frames, m.fuel_used or 0, math.floor(active.x), math.floor(active.y), passed, tried))
    wait = 60
end

function M.on_turn(worm)
    turn = turn + 1
    active, wait, phase, move, looked = worm, 80, "look", nil, 0
    at = wa.random(0, 9999)
end

function M.on_frame(worm)
    if wait > 0 then
        wait = wait - 1
        return
    end
    if phase == "look" then
        if not nav.ready() then return end
        local size = wa.world.size()
        local cols, rows = math.floor(size.w / M.step_x), math.floor(size.h / M.step_y)
        for _ = 1, M.per_frame do
            at, looked = (at + 1) % (cols * rows), looked + 1
            local here = nav.spot({ x = (at % cols) * M.step_x + 8, y = math.floor(at / cols) * M.step_y + 20 })
            if here and not here.wet and not here.hazard and fresh(here) and roofed(here) and #nav.reach(here, { fuel = 30, seconds = 30 }).air:spots(8) > 0 then
                wa.log(string.format("WALL turn %d: worm put at %d,%d", turn, here.x, here.y))
                used[#used + 1] = here
                worm:warp({ x = here.x, y = here.y, vx = 0, vy = 0 })
                phase, wait = "fly", 60
                return
            end
        end
        if looked > cols * rows then
            wa.log(string.format("WALL SKIP: turn %d, no roofed place with a flight", turn))
            phase = "done"
            ai.use(worm, "skip_go")
        end
        return
    end
    if phase == "fly" then
        if not nav.ready() then return end
        local reach = nav.reach(worm, { fuel = 30, seconds = 30 })
        local best
        for _, spot in ipairs(reach.air:spots(8)) do
            if not best or spot.frames > best.frames then best = spot end
        end
        phase = "flying"
        if not best then
            wa.log(string.format("WALL FAIL: turn %d, nothing to fly to from %d,%d after the warp", turn, math.floor(worm.x), math.floor(worm.y)))
            ai.use(worm, "skip_go")
            phase = "done"
            return
        end
        tried = tried + 1
        wa.log(string.format("WALL start: turn %d, from %d,%d to %d,%d (%d frames)", turn, math.floor(worm.x), math.floor(worm.y), best.x, best.y, best.frames))
        move = reach.air:move_to(best, { free_jetpack = true, on_done = finished })
        return
    end
    if phase == "flying" and move and move.status ~= "running" then
        phase = "done"
        ai.use(worm, "skip_go")
    end
end

return M
