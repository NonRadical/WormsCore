-- Shot test: each turn fires one shot from a list and logs the missile every frame, to measure how shots fly.
-- Lines start with SHOT.

local M = {}

local shots = {
    { "bazooka", 0.75, 0.5 }, { "bazooka", 0.75, 1.0 }, { "bazooka", 0.6, 0.3 }, { "bazooka", 0.9, 0.8 },
    { "grenade", 0.75, 0.5, 3 }, { "grenade", 0.65, 0.8, 5 }, { "grenade", 0.8, 0.3, 2 }, { "grenade", 0.75, 0.6, 1 },
}
local turn, wait, fired = 0, 0, false

wa.on.missile_frame(function(m)
    if m.phase ~= "post" then return end
    wa.log(string.format("SHOT m %s %s %.3f %.3f %.4f %.4f", tostring(m.id), tostring(m.weapon), m.x, m.y, m.vx, m.vy))
end)

function M.on_turn(worm)
    turn = turn + 1
    wait, fired = 60, false
end

function M.on_frame(worm)
    wait = wait - 1
    if wait > 0 or fired then return end
    fired = true
    local shot = shots[(turn - 1) % #shots + 1]
    local ok, why = ai.use(worm, shot[1], { aim = shot[2], power = shot[3], fuse = shot[4], facing = turn % 2 == 0 and -1 or 1 })
    wa.log(string.format("SHOT fire turn %d %s aim %.2f power %.2f fuse %s facing %d: %s %s; worm %.3f,%.3f wind %.5f gravity %.5f", turn, shot[1], shot[2], shot[3],
        tostring(shot[4]), turn % 2 == 0 and -1 or 1, tostring(ok), tostring(why), worm.x, worm.y, wa.world.wind(), wa.world.gravity()))
end

return M
