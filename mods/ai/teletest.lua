-- Teleport test: each turn the worm is given a teleport and sent to a standing spot far across the map.
-- Lines start with TELE: where it was sent, what the game said, and where it stood afterwards.

local M = {}

M.wait = 60    -- Frames into the turn before the teleport.
M.settle = 150 -- Frames after it before the landing is read.

local turn, frame, sent, target, from = 0, 0, nil, nil, nil

function M.on_turn(worm)
    turn = turn + 1
    frame, sent, target, from = 0, nil, nil, nil
end

function M.on_frame(worm)
    frame = frame + 1
    if frame < M.wait or not nav.ready() then return end
    if sent == nil then
        worm:ammo("teleport", { set = 1 })
        local size = wa.world.size()
        local step = turn * 97
        for try = 0, 40 do
            local x = (math.floor(worm.x) + size.w / 2 + step + try * 53) % size.w
            local spot = nav.spot({ x = x, y = 40 + (try * 61) % (size.h - 80) })
            if spot and not spot.wet and not spot.hazard then
                target = spot
                break
            end
        end
        if not target then
            wa.log(string.format("TELE turn %d: no spot found", turn))
            sent = false
            ai.use(worm, "skip_go")
            return
        end
        from = { x = math.floor(worm.x), y = math.floor(worm.y) }
        local ok, why = ai.teleport(worm, target)
        sent = frame
        wa.log(string.format("TELE turn %d: worm %d from %d,%d to %d,%d: %s", turn, worm.id, from.x, from.y, target.x, target.y, ok and "sent" or tostring(why)))
        return
    end
    if sent and frame == sent + M.settle then
        local dx, dy = worm.x - target.x, worm.y - target.y
        local off = math.sqrt(dx * dx + dy * dy)
        wa.log(string.format("TELE %s: turn %d, worm %d stands at %.0f,%.0f, %.0f px from the spot, state %s", off <= 12 and "PASS" or "FAIL", turn, worm.id, worm.x, worm.y, off, tostring(worm.state_label)))
    end
end

return M
