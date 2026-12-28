-- Gun test: each turn fires a gun (uzi, minigun, handgun, shotgun in turn) level at the land and logs what land went, how long it took and what it cost the worm.
-- Lines start with UZI.

local M = {}

local guns = { "uzi", "minigun", "handgun", "shotgun" }
local aims = { 0.5, 0.5, 0.42, 0.58 }
local rows = { -24, -16, -8, 0, 8, 16, 24 }
local turn, frame, fired, gun, facing, before, health, start, last_change, quiet, done, presses, aim = 0, 0, nil, nil, 1, nil, 0, nil, 0, 0, false, 0, 0.5

-- Per row, the land pixels in the first 160 px in front of the worm.
local function land(at)
    local out = {}
    for i, dy in ipairs(rows) do
        local first, count = -1, 0
        for run = 0, 160 do
            if nav.solid(math.floor(at.x) + facing * run, math.floor(at.y) + dy) then
                count = count + 1
                if first < 0 then first = run end
            end
        end
        out[i] = { first = first, count = count }
    end
    return out
end

local seen

function M.on_turn(worm)
    if fired and not done and seen then
        wa.log(string.format("UZI cut short %s: last seen +%d, health %d to %d, moved %.1f", tostring(gun), seen.frame, health, seen.worm.hp, math.abs(seen.worm.x - start.x) + math.abs(seen.worm.y - start.y)))
    end
    seen = nil
    turn = turn + 1
    frame, fired, done, presses, quiet = 0, nil, false, 0, 0
end

function M.on_frame(worm)
    frame = frame + 1
    if frame < 60 or done or not nav.ready() then return end
    if not fired then
        gun = guns[(turn - 1) % #guns + 1]
        aim = aims[(math.floor((turn - 1) / #guns)) % #aims + 1]
        -- Faces the side with land nearer.
        facing = 1
        local right, left
        for run = 6, 160 do
            if not right and nav.solid(math.floor(worm.x) + run, math.floor(worm.y)) then right = run end
            if not left and nav.solid(math.floor(worm.x) - run, math.floor(worm.y)) then left = run end
        end
        if left and (not right or left < right) then facing = -1 end
        worm:ammo(gun, { set = 2 })
        start = { x = worm.x, y = worm.y }
        before, health = land(start), worm.hp
        local ok, why = ai.use(worm, gun, { aim = aim, facing = facing })
        fired, presses = frame, 1
        wa.log(string.format("UZI turn %d %s aim %.2f facing %d: %s %s at %.1f,%.1f, land %s px ahead", turn, gun, aim, facing, tostring(ok), tostring(why), worm.x, worm.y, tostring(facing < 0 and left or right)))
        if not ok then done = true end
        return
    end
    seen = { frame = frame - fired, worm = worm }
    local status = ai.turn_status()
    if frame - fired == 5 or frame - fired == 40 or frame - fired == 100 then
        wa.log(string.format("UZI +%d: using %s, retreat %s, %.1f s left", frame - fired, tostring(ai.is_using()), tostring(status:is_in_retreat_time()), status:time_remaining() or -1))
    end
    -- The shotgun and handgun may take another press.
    if (frame - fired == 110 or frame - fired == 170) and not status:is_in_retreat_time() then
        local ok, why = ai.use(worm, gun, { aim = aim, facing = facing })
        presses = presses + 1
        wa.log("UZI pressed again: " .. tostring(ok) .. " " .. tostring(why))
    end
    -- Guns that start the retreat are measured before the turn ends, the others after a second press.
    if frame - fired < (status:is_in_retreat_time() and 125 or 240) or not nav.ready() then return end
    done = true
    local after = land(start)
    local parts = {}
    for i, dy in ipairs(rows) do parts[#parts + 1] = string.format("%d: %d>%d (%d gone)", dy, before[i].first, after[i].first, before[i].count - after[i].count) end
    wa.log(string.format("UZI result %s aim %.2f: %s; health %d to %d, moved %.1f, presses %d", gun, aim, table.concat(parts, ", "), health, worm.hp, math.abs(worm.x - start.x) + math.abs(worm.y - start.y), presses))
end

return M
