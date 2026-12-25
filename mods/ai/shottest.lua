-- Shot test: each turn fires one shot from a list and compares the missile with the model's flight frame by frame, to measure how shots fly.
-- Lines start with SHOT; "SHOT result" has the frame the two part at and how far apart they end.

local M = {}

local shots = {
    { "grenade", 0.75, 0.5, 3 }, { "grenade", 0.655, 0.83, 5 }, { "grenade", 0.88, 0.475, 2 }, { "grenade", 0.6, 0.6, 4 }, { "grenade", 0.555, 0.415, 3 }, { "grenade", 0.74, 0.625, 5 },
    { "grenade", 0.9, 0.5, 4 }, { "grenade", 0.5, 0.25, 3 }, { "bazooka", 0.755, 0.515 }, { "bazooka", 0.6, 0.3 },
}
local turn, wait, fired = 0, 0, false
local flight -- The shot in the air: its model path, frames seen, where the two parted.
M.verbose = ai.arg("wkshot") == "frames"
M.mask_shown = {}

local function finish()
    if not flight or flight.done then return end
    flight.done = true
    -- Every frame of the real flight in 16.16 with the land as it was at the throw, for trying flight rules against offline.
    if ai.repro and flight.weapon == "grenade" then
        ai.repro("shot_test", { turn = flight.turn, aim = flight.aim, power = flight.power, facing = flight.facing, from_x = math.floor(flight.from_x * 65536 + 0.5),
            from_y = math.floor(flight.from_y * 65536 + 0.5), gravity = math.floor(wa.world.gravity() * 65536 + 0.5), parted = flight.parted or 0, frames = flight.all }, true)
    end
    local model = flight.path[math.min(flight.frames, #flight.path)]
    local off = model and flight.last and math.sqrt((model.x - flight.last.x) * (model.x - flight.last.x) + (model.y - flight.last.y) * (model.y - flight.last.y)) or -1
    wa.log(string.format("SHOT result turn %d %s: %d frames, %d speed changes, parted at frame %s, %.1f px apart at the end", flight.turn, flight.weapon, flight.frames, flight.changes,
        tostring(flight.parted or "-"), off))
end

wa.on.missile_frame(function(m)
    if m.phase ~= "post" or not flight or flight.done or m.weapon ~= flight.weapon then return end
    if not flight.id then
        flight.id = m.id
        -- The event's id is a handle; the list of missiles has the entity's address.
        local list = wa.missiles.all()
        local address = list[#list] and list[#list].id
        local m = { id = address or 0 }
        if true then
        local fields = {}
        for _, offset in ipairs({ 0x34, 0x38, 0x40, 0x58, 0x5C, 0x60, 0x6C, 0x70, 0x74, 0x330, 0x344, 0x348 }) do
            fields[#fields + 1] = string.format("+%X=%s", offset, ai.peek and string.format("0x%X", ai.peek(m.id, offset) or -1) or "?")
        end
        wa.log("SHOT fields " .. flight.weapon .. " " .. table.concat(fields, " "))
        -- The missile's collision mask, read as wkNav reads a worm's.
        local shape = ai.peek and ai.peek(m.id, 0xDC)
        wa.log(string.format("SHOT id %s vtable %s shape %s", tostring(m.id), tostring(ai.peek and ai.peek(m.id, 0)), tostring(shape)))
        if shape and not M.mask_shown[flight.weapon] then
            M.mask_shown[flight.weapon] = true
            local w, h, cx, cy, grid = ai.peek(shape, 0xC), ai.peek(shape, 0x10), ai.peek(shape, 0x14), ai.peek(shape, 0x18), ai.peek(shape, 0x1C)
            local bits, stride = grid and ai.peek(grid, 0x8), grid and ai.peek(grid, 0x10)
            wa.log(string.format("SHOT mask %s x %s centre %s,%s masked %s stride %s", tostring(w), tostring(h), tostring(cx), tostring(cy), tostring(ai.peek(shape, 4)), tostring(stride)))
            if bits and w and h and w <= 64 and h <= 64 then
                for y = 0, h - 1 do
                    local row = {}
                    for x = 0, w - 1 do
                        local byte = (ai.peek(bits, y * stride + (x >> 3)) or 0) & 0xFF
                        row[#row + 1] = (byte >> (x & 7)) & 1 == 1 and (x == cx and y == cy and "O" or "#") or (x == cx and y == cy and "o" or ".")
                    end
                    wa.log("SHOT mask " .. table.concat(row))
                end
            end
        end
        end
    end
    flight.frames = flight.frames + 1
    if flight.frames == 1 then wa.log(string.format("SHOT launch %s aim %.4f power %.4f facing %d: speed %.1f %.1f at %.1f %.1f from %.1f %.1f", flight.weapon, flight.aim, flight.power, flight.facing, m.vx * 65536, m.vy * 65536, m.x * 65536, m.y * 65536, flight.from_x * 65536, flight.from_y * 65536)) end
    local was = flight.last
    if was and (math.abs(m.vx - was.vx) > 0.01 or math.abs(m.vy - was.vy - 0.24) > 0.01) then
        flight.changes = flight.changes + 1
        if flight.changes <= 6 then
            wa.log(string.format("SHOT change frame %d: %.2f,%.2f speed %.3f,%.3f -> %.2f,%.2f speed %.3f,%.3f", flight.frames, was.x, was.y, was.vx, was.vy, m.x, m.y, m.vx, m.vy))
            -- The land round the place it ended the frame at (a), which is where it hit when the frame's rest was lost.
            if flight.changes <= 2 then
                local cx, cy = math.floor(m.x), math.floor(m.y)
                for y = cy - 7, cy + 7 do
                    local row = {}
                    for x = cx - 9, cx + 9 do row[#row + 1] = (x == cx and y == cy) and "a" or (x == math.floor(was.x) and y == math.floor(was.y)) and "b" or nav.solid(x, y) and "#" or "." end
                    wa.log("SHOT land " .. table.concat(row))
                end
            end
        end
    end
    flight.last = { x = m.x, y = m.y, vx = m.vx, vy = m.vy }
    local f = flight.all
    f[#f + 1], f[#f + 2], f[#f + 3], f[#f + 4] = math.floor(m.x * 65536 + 0.5), math.floor(m.y * 65536 + 0.5), math.floor(m.vx * 65536 + 0.5), math.floor(m.vy * 65536 + 0.5)
    local model = flight.path[flight.frames]
    if M.verbose then wa.log(string.format("SHOT m %d %.3f %.3f %.4f %.4f model %s", flight.frames, m.x, m.y, m.vx, m.vy, model and string.format("%.2f %.2f", model.x, model.y) or "-")) end
    flight.recent[#flight.recent + 1] = string.format("%d: real %.3f,%.3f speed %.4f,%.4f model %s", flight.frames, m.x, m.y, m.vx, m.vy, model and string.format("%.3f,%.3f", model.x, model.y) or "-")
    if model and not flight.parted and math.sqrt((model.x - m.x) * (model.x - m.x) + (model.y - m.y) * (model.y - m.y)) > 3 then
        flight.parted = flight.frames
        wa.log(string.format("SHOT parted frame %d: real %.2f,%.2f speed %.3f,%.3f, model %.2f,%.2f", flight.frames, m.x, m.y, m.vx, m.vy, model.x, model.y))
        -- The frames before it and the land there: r the real one, m the model, w the thrower.
        for i = math.max(1, #flight.recent - 4), #flight.recent do wa.log("SHOT before " .. flight.recent[i]) end
        local cx, cy = math.floor(m.x), math.floor(m.y)
        for y = cy - 9, cy + 9 do
            local row = {}
            for x = cx - 14, cx + 14 do
                row[#row + 1] = (x == cx and y == cy) and "r" or (x == math.floor(model.x) and y == math.floor(model.y)) and "m" or (x == math.floor(flight.from_x) and y == math.floor(flight.from_y)) and "w"
                    or nav.solid(x, y) and "#" or "."
            end
            wa.log(string.format("SHOT at %4d %s", y, table.concat(row)))
        end
        wa.log(string.format("SHOT at left column %d", cx - 14))
    end
end)

function M.on_turn(worm)
    finish()
    turn = turn + 1
    wait, fired = 60, false
end

function M.on_frame(worm)
    wait = wait - 1
    if wait > 0 or fired or not nav.ready() then return end
    fired = true
    local shot = shots[(turn - 1) % #shots + 1]
    local facing = turn % 4 < 2 and -1 or 1
    local path = ai.shot_path(worm, { weapon = shot[1], aim = shot[2], power = shot[3], facing = facing, wind = wa.world.wind() })
    if ai.repro_mark then ai.repro_mark() end
    local ok, why = ai.use(worm, shot[1], { aim = shot[2], power = shot[3], fuse = shot[4], facing = facing })
    flight = { turn = turn, weapon = shot[1], path = path or {}, frames = 0, changes = 0, recent = {}, all = {}, aim = shot[2], power = shot[3], facing = facing, from_x = worm.x, from_y = worm.y }
    wa.log(string.format("SHOT fire turn %d %s aim %.2f power %.2f fuse %s facing %d: %s %s; worm %.3f,%.3f wind %.5f gravity %.5f", turn, shot[1], shot[2], shot[3],
        tostring(shot[4]), facing, tostring(ok), tostring(why), worm.x, worm.y, wa.world.wind(), wa.world.gravity()))
end

return M
