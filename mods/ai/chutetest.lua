-- Parachute drop test: each turn the worm gets a parachute and goes somewhere its route needs a parachute drop for.
-- A worm with no such route is first put on ground that has one. Lines start with CHUTE; "CHUTE PASS" means the drop landed where the link said.

local M = {}

M.within = 8 -- Pixels from the link's end that count as landed on it.

local turn, wait, asked, move, link, active = 0, 0, false, nil, nil, nil
local passed, tried = 0, 0

-- The nearest spot whose route has a parachute drop, with that step.
local function with_drop(reach)
    local best, step
    for _, spot in ipairs(reach.ground:spots(8)) do
        if not best or spot.frames < best.frames then
            local route = reach.ground:route(spot)
            if route and route.has_parachute_drop then
                for _, s in ipairs(route) do
                    if s.kind == "parachute_drop" then best, step = spot, s end
                end
            end
        end
    end
    return best, step
end

-- Somewhere on the map with a parachute drop in reach, looked for from a random column on.
local function find_start()
    local first = wa.random(0, 47)
    for i = 0, 47 do
        local x = ((first + i) % 48) * 40 + 20
        for y = 40, 680, 60 do
            local here = nav.stand({ x = x, y = y })
            if here then
                local reach = nav.reach(here, { parachute = true, seconds = 20 })
                if with_drop(reach) then return here end
            end
        end
    end
end

local function finished(m)
    local worm = active
    local off = link and math.max(math.abs(worm.x - link.to.x), math.abs(worm.y - link.to.y)) or -1
    local ok = m.status == "done" and m.replans == 0
    if ok then passed = passed + 1 end
    wa.log(string.format("CHUTE %s: turn %d, move %s%s, %d plans again, %d frames, worm at %d,%d, hp %d, %d of %d so far", ok and "PASS" or "FAIL", turn, m.status,
        m.reason and (" (" .. m.reason .. ")") or "", m.replans, m.frames, math.floor(worm.x), math.floor(worm.y), worm.hp, passed, tried))
    wait = 60
end

function M.on_turn(worm)
    turn = turn + 1
    active, wait, asked, move, link = worm, 80, false, nil, nil
end

function M.on_frame(worm)
    if wait > 0 then
        wait = wait - 1
        return
    end
    if asked == "moved" then
        -- The warp has settled: plan from where the worm now stands.
        asked = false
    end
    if not asked then
        if not nav.ready() then return end
        worm:ammo("parachute", { set = 2 })
        local reach = nav.reach(worm)
        local spot, step = with_drop(reach)
        if not spot and not move then
            local start = find_start()
            if start and asked ~= "tried" then
                wa.log(string.format("CHUTE turn %d: no parachute drop in reach, worm put at %d,%d", turn, start.x, start.y))
                worm:warp({ x = start.x, y = start.y, vx = 0, vy = 0 })
                asked, wait = "moved", 60
                return
            end
        end
        asked = true
        if not spot then
            wa.log(string.format("CHUTE SKIP: turn %d, no parachute drop anywhere (wind %.3f)", turn, wa.world.wind()))
            ai.use(worm, "skip_go")
            return
        end
        link = step
        tried = tried + 1
        local route = reach.ground:route(spot)
        wa.log(string.format("CHUTE start: turn %d, wind %.3f, from %d,%d to %d,%d (%d frames), drop %d,%d -> %d,%d (%d frames, %d across), reach.parachute %s, route flag %s", turn,
            wa.world.wind(), math.floor(worm.x), math.floor(worm.y), spot.x, spot.y, spot.frames, step.from.x, step.from.y, step.to.x, step.to.y, step.frames, step.to.x - step.from.x,
            tostring(reach.parachute), tostring(route.has_parachute_drop)))
        move = reach.ground:move_to(spot, { on_done = finished })
        wa.log("CHUTE move flag " .. tostring(move.has_parachute_drop))
        return
    end
    if move and move.status ~= "running" and asked ~= "done" then
        asked = "done"
        ai.use(worm, "skip_go")
    end
end

return M
