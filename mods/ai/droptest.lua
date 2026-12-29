-- Drop test: each turn the worm is put on a ledge, faces off it and lets a weapon go, to measure how a dropped thing falls and comes to rest.
-- Lines start with DROP; every drop's frames are kept in 16.16 with the land as a "drop_test" repro record.

local M = {}

M.weapons = { "dynamite", "mine" }
M.min_depth = 40 -- Pixels a ledge must drop to be worth a look.
M.aims = { 0.5, 0.65, 0.8, 0.4, 0.55 }

local turn, wait, phase, active, ledge = 0, 0, "look", nil, nil
local flight -- The thing in the air: its frames and where it started.
local mines_before = {}

local function finish()
    if not flight or flight.done then return end
    flight.done = true
    local last = flight.last
    wa.log(string.format("DROP result turn %d %s: %d frames seen, %d speed changes, ledge %d,%d facing %d %s depth %d, worm %.3f,%.3f, first %s, rest %s", flight.turn, flight.weapon,
        flight.frames, flight.changes, flight.ledge.x, flight.ledge.y, flight.ledge.facing, flight.ledge.kind, flight.ledge.depth, flight.from_x, flight.from_y,
        flight.first and string.format("%.3f,%.3f speed %.4f,%.4f", flight.first.x, flight.first.y, flight.first.vx, flight.first.vy) or "-",
        last and string.format("%.3f,%.3f", last.x, last.y) or "-"))
    if flight.model then
        local m = flight.model
        wa.log(string.format("DROP model turn %d %s: %s%s at %.1f,%.1f after %s frames, parted at frame %s, largest gap %.3f px, real %s, %.1f px apart", flight.turn, flight.weapon, m.lost and "lost" or "", m.rests and "rests" or "",
            m.x, m.y, tostring(m.frames), tostring(flight.parted or "-"), flight.gap or -1, last and string.format("%.1f,%.1f", last.x, last.y) or "-", last and m.x and math.sqrt((m.x - last.x) * (m.x - last.x) + (m.y - last.y) * (m.y - last.y)) or -1))
    end
    if ai.repro then
        ai.repro("drop_test", { turn = flight.turn, weapon = flight.weapon, facing = flight.ledge.facing, ledge = flight.ledge, from_x = math.floor(flight.from_x * 65536 + 0.5),
            from_y = math.floor(flight.from_y * 65536 + 0.5), gravity = math.floor(wa.world.gravity() * 65536 + 0.5), frames = flight.all }, true)
    end
end

-- One frame of the thing seen: m has x, y, vx, vy.
local function seen(m)
    flight.frames = flight.frames + 1
    if not flight.first then
        flight.first = { x = m.x, y = m.y, vx = m.vx or 0, vy = m.vy or 0 }
        wa.log(string.format("DROP first turn %d %s: at %.4f,%.4f speed %.4f,%.4f, worm %.4f,%.4f facing %d, offset %.4f,%.4f", flight.turn, flight.weapon, m.x, m.y, m.vx or 0, m.vy or 0,
            flight.from_x, flight.from_y, flight.ledge.facing, m.x - flight.from_x, m.y - flight.from_y))
    end
    local was = flight.last
    if was and m.vx and (math.abs(m.vx - was.vx) > 0.01 or math.abs(m.vy - was.vy - 0.24) > 0.01) then
        flight.changes = flight.changes + 1
        if flight.changes <= 8 then
            wa.log(string.format("DROP change frame %d: %.3f,%.3f speed %.4f,%.4f -> %.3f,%.3f speed %.4f,%.4f", flight.frames, was.x, was.y, was.vx, was.vy, m.x, m.y, m.vx, m.vy))
        end
    end
    flight.last = { x = m.x, y = m.y, vx = m.vx or 0, vy = m.vy or 0 }
    -- The model's flight beside it: the largest gap and the frame the two part at.
    local p = flight.model and flight.model.path and flight.model.path[flight.frames]
    if p then
        local gap = math.max(math.abs(p.x - m.x), math.abs(p.y - m.y))
        flight.gap = math.max(flight.gap or 0, gap)
        if gap > 0.01 and not flight.parted then
            flight.parted = flight.frames
            wa.log(string.format("DROP parted frame %d: real %.4f,%.4f speed %.4f,%.4f model %.4f,%.4f", flight.frames, m.x, m.y, m.vx or 0, m.vy or 0, p.x, p.y))
        end
    end
    local f = flight.all
    if #f < 4 * 400 then
        f[#f + 1], f[#f + 2], f[#f + 3], f[#f + 4] = math.floor(m.x * 65536 + 0.5), math.floor(m.y * 65536 + 0.5), math.floor((m.vx or 0) * 65536 + 0.5), math.floor((m.vy or 0) * 65536 + 0.5)
    end
end

wa.on.missile_frame(function(m)
    if m.phase ~= "post" or not flight or flight.done or flight.weapon == "mine" then return end
    if not flight.id then
        flight.id = m.id
        local list = wa.missiles.all()
        local address = list[#list] and list[#list].id
        if address and ai.peek then
            local fields = {}
            for _, offset in ipairs({ 0x6C, 0x70, 0x74 }) do fields[#fields + 1] = string.format("+%X=0x%X", offset, ai.peek(address, offset) or -1) end
            local shape = ai.peek(address, 0xDC)
            local w, h, cx, cy = shape and ai.peek(shape, 0xC), shape and ai.peek(shape, 0x10), shape and ai.peek(shape, 0x14), shape and ai.peek(shape, 0x18)
            wa.log(string.format("DROP fields %s weapon %s: %s mask %s x %s centre %s,%s", flight.weapon, tostring(m.weapon), table.concat(fields, " "), tostring(w), tostring(h), tostring(cx), tostring(cy)))
        end
    end
    if m.id ~= flight.id then return end
    seen(m)
end)

function M.on_turn(worm)
    finish()
    turn = turn + 1
    active, wait, phase, ledge = worm, 80, "look", nil
end

function M.on_frame(worm)
    -- A mine is not a missile: the new one in the list is followed.
    if flight and not flight.done and flight.weapon == "mine" then
        for _, mine in ipairs(wa.mines.all()) do
            if not mines_before[mine.id] then
                if not flight.id then
                    flight.id = mine.id
                    if ai.peek then
                        local shape = ai.peek(mine.id, 0xDC)
                        wa.log(string.format("DROP fields mine: +6C=0x%X +70=0x%X +74=0x%X mask %s x %s centre %s,%s", ai.peek(mine.id, 0x6C) or -1, ai.peek(mine.id, 0x70) or -1, ai.peek(mine.id, 0x74) or -1,
                            tostring(shape and ai.peek(shape, 0xC)), tostring(shape and ai.peek(shape, 0x10)), tostring(shape and ai.peek(shape, 0x14)), tostring(shape and ai.peek(shape, 0x18))))
                    end
                end
                if mine.id == flight.id then
                    -- Position and speed straight from the entity, in 16.16.
                    local x, y = ai.peek(mine.id, 0x84), ai.peek(mine.id, 0x88)
                    local vx, vy = ai.peek(mine.id, 0x90), ai.peek(mine.id, 0x94)
                    local function signed(v) return v and (v >= 0x80000000 and v - 0x100000000 or v) or 0 end
                    seen({ x = x and signed(x) / 65536 or mine.x, y = y and signed(y) / 65536 or mine.y, vx = signed(vx) / 65536, vy = signed(vy) / 65536 })
                end
            end
        end
    end
    if wait > 0 then
        wait = wait - 1
        return
    end
    if phase == "look" then
        if not nav.ready() then return end
        local all, good = nav.ledges(), {}
        for _, l in ipairs(all) do
            local spot = nav.spot(l)
            if l.depth >= M.min_depth and spot and not spot.wet and not spot.hazard then good[#good + 1] = l end
        end
        if #good == 0 then
            wa.log(string.format("DROP SKIP: turn %d, no ledge among %d", turn, #all))
            phase = "done"
            ai.use(worm, "skip_go")
            return
        end
        ledge = good[wa.random(1, #good)]
        local kinds = {}
        for _, l in ipairs(all) do kinds[l.kind] = (kinds[l.kind] or 0) + 1 end
        wa.log(string.format("DROP turn %d: %d ledges (%d drop, %d fall, %d water), worm put at %d,%d facing %d over a %s of %d px", turn, #all, kinds.drop or 0, kinds.fall or 0, kinds.water or 0,
            ledge.x, ledge.y, ledge.facing, ledge.kind, ledge.depth))
        worm:warp({ x = ledge.x, y = ledge.y, vx = 0, vy = 0, facing = ledge.facing })
        phase, wait = "drop", 70
        return
    end
    if phase == "drop" then
        local weapon = M.weapons[(turn - 1) % #M.weapons + 1]
        worm:ammo(weapon, { set = 2 })
        mines_before = {}
        for _, mine in ipairs(wa.mines.all()) do mines_before[mine.id] = true end
        if ai.repro_mark then ai.repro_mark() end
        flight = { turn = turn, weapon = weapon, ledge = ledge, frames = 0, changes = 0, all = {}, from_x = worm.x, from_y = worm.y }
        local aim = M.aims[(math.floor((turn - 1) / 2)) % #M.aims + 1]
        if ai.drop then flight.model = ai.drop(worm, { weapon = weapon, facing = ledge.facing, aim = aim, path = true }) end
        local near = nav.ledge_near(worm, 60)
        local ok, why = ai.use(worm, weapon, { facing = ledge.facing, aim = aim })
        wa.log(string.format("DROP aim %.2f", aim))
        wa.log(string.format("DROP use turn %d %s facing %d: %s %s; worm %.4f,%.4f (ledge %d,%d), ledge_near %s", turn, weapon, ledge.facing, tostring(ok), tostring(why), worm.x, worm.y, ledge.x, ledge.y,
            near[1] and string.format("%s at %d px, descent %d", near[1].kind, near[1].distance, near[1].descent) or "none"))
        phase = "done"
    end
end

return M
