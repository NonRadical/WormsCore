-- Parachute fall test: each turn lifts the worm high over where it stands and lets it fall, to measure what the parachute does.
-- Lines start with CHUTE.

local M = {}

M.lift = 260 -- Most pixels the worm is lifted.
M.cases = {
    "parachute selected",
    "bazooka selected",
    "parachute selected, fire pressed while it is open",
    "parachute selected 5 frames into the fall",
    "bazooka selected, parachute used once the worm falls fast",
    "parachute selected again",
}

local turn, frame, case, at, start_hp, opened, pressed, landed

-- Pixels of clear air over the worm, measured across its width.
local function clear_above(worm)
    local x, y = math.floor(worm.x), math.floor(worm.y)
    local up = 0
    while up < M.lift and y - 12 - up > 4 do
        for dx = -6, 6, 3 do
            if nav.solid(x + dx, y - 12 - up) then return up end
        end
        up = up + 1
    end
    return up
end

function M.on_turn(worm)
    turn = (turn or 0) + 1
    frame, at, opened, pressed, landed = 0, nil, nil, nil, nil
    case = (turn - 1) % #M.cases + 1
end

local function line(worm, text)
    local status = ai.turn_status()
    wa.log(string.format("CHUTE %s at %.1f,%.1f v %.3f,%.3f state 0x%X hp %d chutes %s, %.1f s left%s", text, worm.x, worm.y, worm.vx, worm.vy, worm.state_id or 0, worm.hp,
        tostring(worm:ammo("parachute")), status:time_remaining() or -1, status:is_in_retreat_time() and " retreat" or ""))
end

function M.on_frame(worm)
    frame = frame + 1
    if frame < 60 or not nav.ready() and not at then return end
    if not at then
        local up = clear_above(worm)
        if turn <= 2 then worm:ammo("parachute", { set = 3 }) end -- Once a team, so the log shows when the game takes one.
        local picked = case == 2 or case == 4 or case == 5
        local ok = worm:equip(picked and "bazooka" or "parachute")
        start_hp = worm.hp
        wa.log(string.format("CHUTE turn %d: %s, lifted %d px, wind %s, equip %s", turn, M.cases[case], up, tostring(wa.world.wind()), tostring(ok)))
        worm:warp({ x = worm.x, y = worm.y - up, vx = 0, vy = 0 })
        at = frame
        return
    end
    local n = frame - at
    local state = worm.state_id or 0
    if case == 4 and n == 5 then wa.log("CHUTE equip in the fall: " .. tostring(worm:equip("parachute"))) end
    if case == 5 and not pressed and worm.vy > 8.5 then
        pressed = n
        local ok, why = ai.use(worm, "parachute")
        wa.log("CHUTE used in a fast fall: " .. tostring(ok) .. " " .. tostring(why))
    end
    if state == 0x7D and not opened then
        opened = n
        line(worm, "+" .. n .. " OPEN")
    end
    if case == 3 and opened and not pressed and n == opened + 40 then
        pressed = n
        local ok, why = ai.use(worm, "parachute")
        wa.log("CHUTE fire while open: " .. tostring(ok) .. " " .. tostring(why))
    end
    local standing = state == 0x65 or state == 0x67
    if standing and not landed and n > 10 then
        landed = n
        line(worm, string.format("+%d LANDED case %d, lost %d hp, opened %s,", n, case, start_hp - worm.hp, tostring(opened)))
    end
    if not landed and (n <= 30 or n % 5 == 0) or landed and n - landed <= 150 and (n - landed) % 50 == 0 then line(worm, "+" .. n) end
    if landed and n - landed == 150 then
        local ok, why = ai.use(worm, "skip_go")
        wa.log("CHUTE skip: " .. tostring(ok) .. " " .. tostring(why))
    end
end

return M
