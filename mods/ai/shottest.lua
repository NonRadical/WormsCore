-- Shot test: each turn fires one shot from a list and compares the missile with the model's flight frame by frame, to measure how shots fly.
-- Lines start with SHOT; "SHOT result" has the frame the two part at and how far apart they end.

local M = {}

local shots = {
    { "grenade", 0.75, 0.5, 3 }, { "grenade", 0.65, 0.8, 5 }, { "grenade", 0.8, 0.3, 2 }, { "grenade", 0.6, 0.6, 4 }, { "grenade", 0.55, 0.4, 3 }, { "grenade", 0.7, 1.0, 5 },
    { "grenade", 0.9, 0.5, 4 }, { "grenade", 0.5, 0.25, 3 }, { "bazooka", 0.75, 0.5 }, { "bazooka", 0.6, 0.3 },
}
local turn, wait, fired = 0, 0, false
local flight -- The shot in the air: its model path, frames seen, where the two parted.
M.verbose = ai.arg("wkshot") == "frames"
M.mask_shown = {}

local function finish()
    if not flight or flight.done then return end
    flight.done = true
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
    local model = flight.path[flight.frames]
    if M.verbose then wa.log(string.format("SHOT m %d %.3f %.3f %.4f %.4f model %s", flight.frames, m.x, m.y, m.vx, m.vy, model and string.format("%.2f %.2f", model.x, model.y) or "-")) end
    if model and not flight.parted and math.sqrt((model.x - m.x) * (model.x - m.x) + (model.y - m.y) * (model.y - m.y)) > 3 then
        flight.parted = flight.frames
        wa.log(string.format("SHOT parted frame %d: real %.2f,%.2f speed %.3f,%.3f, model %.2f,%.2f", flight.frames, m.x, m.y, m.vx, m.vy, model.x, model.y))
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
    local ok, why = ai.use(worm, shot[1], { aim = shot[2], power = shot[3], fuse = shot[4], facing = facing })
    flight = { turn = turn, weapon = shot[1], path = path or {}, frames = 0, changes = 0 }
    wa.log(string.format("SHOT fire turn %d %s aim %.2f power %.2f fuse %s facing %d: %s %s; worm %.3f,%.3f wind %.5f gravity %.5f", turn, shot[1], shot[2], shot[3],
        tostring(shot[4]), facing, tostring(ok), tostring(why), worm.x, worm.y, wa.world.wind(), wa.world.gravity()))
end

return M
