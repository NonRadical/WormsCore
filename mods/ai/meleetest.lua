-- Close-range weapon test: each turn an enemy is put a set distance in front of the worm on level ground and one weapon is used on it; logs what it cost each worm and where the enemy went.
-- Lines start with MELEE.

local worms = require("worms")

local M = {}

local weapons = { "fire_punch", "baseball_bat", "uzi", "fire_punch", "baseball_bat", "dragon_ball", "uzi", "shotgun" }
local gaps = { 14, 22, 30, 60, 90, 130, 10, 44 }
local turn, frame, fired, last = 0, 0, nil, nil

-- Level ground a gap away on one side: the standing position there, or nil.
local function place(worm, facing, gap)
    local spot = nav.stand({ x = math.floor(worm.x) + facing * gap, y = math.floor(worm.y) })
    if spot and math.abs(spot.y - worm.y) <= 4 and math.abs(spot.x - (math.floor(worm.x) + facing * gap)) <= 2 then return spot end
    return nil
end

function M.on_turn(worm)
    if last then
        local e, w = last.enemy, last.worm
        wa.log(string.format("MELEE result %s gap %d: enemy hp %d to %d, moved %d,%d; worm hp %d to %d, moved %d,%d; presses %d, retreat %s",
            last.weapon, last.gap, last.enemy_hp, e.hp or -1, math.floor((e.x or 0) - last.enemy_at.x), math.floor((e.y or 0) - last.enemy_at.y),
            last.worm_hp, w.hp or -1, math.floor((w.x or 0) - last.worm_at.x), math.floor((w.y or 0) - last.worm_at.y), last.presses, tostring(last.retreat)))
    end
    last = nil
    turn = turn + 1
    frame, fired = 0, nil
end

function M.on_frame(worm)
    frame = frame + 1
    if frame < 60 or not nav.ready() then return end
    if not fired then
        -- The weapon moves on a place each round, so every worm gets every weapon in time.
        local round = math.floor((turn - 1) / #weapons)
        local weapon = weapons[(turn - 1 + round) % #weapons + 1]
        local gap = gaps[round % #gaps + 1]
        local enemy = worms.enemies(worm)[1]
        if not enemy then return end
        local facing, spot = 1, place(worm, 1, gap)
        if not spot then facing, spot = -1, place(worm, -1, gap) end
        fired = frame
        if not spot then
            wa.log(string.format("MELEE turn %d %s gap %d: no level ground at that gap", turn, weapon, gap))
            ai.use(worm, "skip_go")
            return
        end
        enemy:warp({ x = spot.x, y = spot.y, vx = 0, vy = 0 })
        worm:ammo(weapon, { set = 3 })
        last = { weapon = weapon, gap = gap, enemy = enemy, worm = worm, enemy_hp = enemy.hp, worm_hp = worm.hp, enemy_at = { x = spot.x, y = spot.y },
            worm_at = { x = worm.x, y = worm.y }, facing = facing, presses = 0, wait = 25 }
        return
    end
    if not last then return end
    -- The enemy is given a moment to settle, then fire is pressed, again after a while for guns that leave the clock running.
    local since = frame - fired
    local status = ai.turn_status()
    last.retreat = status:is_in_retreat_time()
    if since == last.wait or ((since == last.wait + 60 or since == last.wait + 120) and not status:is_in_retreat_time() and last.presses > 0) then
        local ok, why = ai.use(worm, last.weapon, { aim = 0.5, facing = last.facing, power = 1 })
        if ok then last.presses = last.presses + 1 end
        wa.log(string.format("MELEE turn %d %s gap %d press: %s %s, state %s", turn, last.weapon, last.gap, tostring(ok), tostring(why), tostring(worm.state)))
    end
    if since == last.wait + 20 or since == last.wait + 50 then
        wa.log(string.format("MELEE +%d: enemy hp %d at %d,%d speed %.1f,%.1f; worm at %d,%d state %s, retreat %s", since - last.wait, last.enemy.hp, math.floor(last.enemy.x), math.floor(last.enemy.y),
            last.enemy.vx or 0, last.enemy.vy or 0, math.floor(worm.x), math.floor(worm.y), tostring(worm.state), tostring(last.retreat)))
    end
end

return M
