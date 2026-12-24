-- Blow torch test: each turn lights the torch at an aim from a list and logs where the worm goes, to measure how it digs.
-- Lines start with TORCH.

local M = {}

local aims = { 0.5, 0.62, 0.38, 0.75, 0.25 }
local turn, frame, lit = 0, 0, nil

function M.on_turn(worm)
    turn = turn + 1
    frame, lit = 0, nil
end

function M.on_frame(worm)
    frame = frame + 1
    if frame < 60 then return end
    local status = ai.turn_status()
    if not lit then
        if worm:ammo("blow_torch") == 0 then worm:ammo("blow_torch", { set = 3 }) end
        local aim = aims[(turn - 1) % #aims + 1]
        local ok, why = ai.use(worm, "blow_torch", { aim = aim, facing = turn % 2 == 0 and -1 or 1 })
        lit = frame
        wa.log(string.format("TORCH turn %d aim %.2f facing %d: %s %s at %.1f,%.1f", turn, aim, turn % 2 == 0 and -1 or 1, tostring(ok), tostring(why), worm.x, worm.y))
        return
    end
    if (frame - lit) % 10 == 0 then
        wa.log(string.format("TORCH +%d at %.1f,%.1f v %.2f,%.2f, %.1f s left%s", frame - lit, worm.x, worm.y, worm.vx, worm.vy, status:time_remaining() or -1,
            status:is_in_retreat_time() and " retreat" or ""))
    end
    -- Every other turn the fire key is pressed again, to see whether that puts the torch out.
    if turn % 2 == 0 and frame - lit == 120 then
        local ok, why = ai.use(worm, "blow_torch")
        wa.log("TORCH pressed again: " .. tostring(ok) .. " " .. tostring(why))
    end
end

return M
