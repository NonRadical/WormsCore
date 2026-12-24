-- Pneumatic drill test: each turn starts the drill and logs where the worm goes, to measure how it digs.
-- Lines start with DRILL.

local M = {}

local turn, frame, lit = 0, 0, nil

function M.on_turn(worm)
    turn = turn + 1
    frame, lit = 0, nil
end

-- Pixels of land straight under the worm before the first air, and the air under that.
local function column(worm)
    local x, y = math.floor(worm.x), math.floor(worm.y) + 8
    local land, air = 0, 0
    while land < 300 and nav.solid(x, y + land) do land = land + 1 end
    while air < 300 and not nav.solid(x, y + land + air) do air = air + 1 end
    return land, air
end

function M.on_frame(worm)
    frame = frame + 1
    if frame < 60 or not nav.ready() and not lit then return end
    local status = ai.turn_status()
    if not lit then
        if worm:ammo("pneumatic_drill") == 0 then worm:ammo("pneumatic_drill", { set = 3 }) end
        local land, air = column(worm)
        local ok, why = ai.use(worm, "pneumatic_drill")
        lit = frame
        wa.log(string.format("DRILL turn %d: %s %s at %.1f,%.1f, %d px of land under it then %d of air", turn, tostring(ok), tostring(why), worm.x, worm.y, land, air))
        return
    end
    if (frame - lit) % 10 == 0 and frame - lit <= 400 then
        wa.log(string.format("DRILL +%d at %.1f,%.1f v %.2f,%.2f state 0x%X drilling %s, %.1f s left%s", frame - lit, worm.x, worm.y, worm.vx, worm.vy, worm.state_id or 0, tostring(worm.drilling),
            status:time_remaining() or -1, status:is_in_retreat_time() and " retreat" or ""))
    end
    -- Every other turn the fire key is pressed again, to see whether that stops the drill.
    if turn % 2 == 0 and frame - lit == 60 then
        local ok, why = ai.use(worm, "pneumatic_drill")
        wa.log("DRILL pressed again: " .. tostring(ok) .. " " .. tostring(why))
    end
end

return M
