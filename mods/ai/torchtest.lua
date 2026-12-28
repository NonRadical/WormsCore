-- Blow torch test: each turn lights the torch at an aim from a list and compares where the worm ends up with the model (ai.torch).
-- Lines start with TORCH; `TORCH result` has the model's and the game's frames and end position.

local M = {}

local aims = { 0.5, 0.39, 0.61, 0.45, 0.56 }
local turn, frame, lit, model, start, done = 0, 0, nil, nil, nil, false
local real, shot

function M.on_turn(worm)
    turn = turn + 1
    frame, lit, model, done = 0, nil, nil, false
end

function M.on_frame(worm)
    frame = frame + 1
    if frame < 60 or done then return end
    if not lit then
        if not nav.ready() then return end
        if worm:ammo("blow_torch") == 0 then worm:ammo("blow_torch", { set = 3 }) end
        local aim = aims[(turn - 1) % #aims + 1]
        local facing = (turn + math.floor(turn / #aims)) % 2 == 0 and -1 or 1
        model = ai.torch(worm, { facing = facing, aim = aim })
        real, shot = { math.floor(worm.x * 65536 + 0.5), math.floor(worm.y * 65536 + 0.5) }, { aim = aim, facing = facing }
        if ai.repro_mark then ai.repro_mark() end
        start = { x = worm.x, y = worm.y }
        local ok, why = ai.use(worm, "blow_torch", { aim = aim, facing = facing })
        lit = frame
        wa.log(string.format("TORCH turn %d aim %.2f facing %d: %s %s at %.1f,%.1f", turn, aim, facing, tostring(ok), tostring(why), worm.x, worm.y))
        if not ok then done = true end
        return
    end
    if frame - lit == 30 then wa.log("TORCH aim field " .. tostring(worm.aim)) end
    real[#real + 1] = math.floor(worm.x * 65536 + 0.5)
    real[#real + 1] = math.floor(worm.y * 65536 + 0.5)
    if frame - lit < 5 or ai.is_digging(worm) then return end
    done = true
    if not model then
        wa.log("TORCH result: no model")
        return
    end
    if ai.repro then ai.repro("torch_test", { aim = shot.aim, facing = shot.facing, real = table.concat(real, ","), model = { frames = model.frames, x = model.x, y = model.y, stop = model.stop } }, true) end
    local off = math.abs(worm.x - model.x) + math.abs(worm.y - model.y)
    wa.log(string.format("TORCH result %s: model %d frames to %.1f,%.1f (%s, fall %d), game about %d frames to %.1f,%.1f, moved %.1f, off %.1f", off <= 4 and "PASS" or "FAIL", model.frames, model.x, model.y,
        model.stop, model.fall, frame - lit, worm.x, worm.y, math.abs(worm.x - start.x) + math.abs(worm.y - start.y), off))
end

return M
