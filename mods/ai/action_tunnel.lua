-- Action "tunnel": the last resort for a worm that cannot get at anyone: dig with the blow torch toward the ground round the nearest enemy.
-- An action is a module with usable(turn) and evaluator(turn).
-- An evaluator has evaluate(), which returns a score from 0 to 1 and keeps the best plan it found in `plan`, and build(), which makes the execute states from that plan.
-- Measured with torchtest.lua: the torch moves the worm about 0.52 px a frame for 250 frames at most (some 130 px), along the aim within about 20 degrees of level,
-- the turn clock stands still meanwhile, it goes out by itself in open air and fire pressed again puts it out; the retreat time follows.

local pause = require("pause")
local scoring = require("scoring")

local M = { name = "tunnel" }

M.weapon = "blow_torch"
M.around_seconds = 4 -- The ground an enemy could walk to in this time counts as the ground round it.
M.beside = { -16, 16, -26, 26 } -- Pixels across from the enemy where standing room is looked for.
M.beside_up = 12     -- The look starts this far above the enemy's middle.
M.beside_drop = 30   -- Standing room further than this below or above the enemy is not beside it.
M.min_across = 40    -- Pixels across the spot must be: the torch cannot dig up or down.
M.min_dug = 10       -- Pixels moved under which the dig counts as failed.
M.min_distance = 50  -- Pixels: nearer than this to the spot, digging is not worth the turn.
M.max_rise = 0.36    -- The steepest the torch is aimed, as rise over run (20 degrees).
M.arrive = 10        -- Pixels across from the spot at which the torch is put out.
M.max_frames = 300   -- The dig is given up after this long.

function M.usable(turn)
    if turn.free_torch and turn.worm:ammo(M.weapon) == 0 then turn.worm:ammo(M.weapon, { set = 1 }) end
    if turn.worm:ammo(M.weapon) == 0 then return false, "no blow torch" end
    return true
end

function M.evaluator(turn)
    local E = { plan = nil, note = "" }

    function E:evaluate()
        local worm = turn.worm
        local enemy, away
        for _, other in ipairs(turn.enemies) do
            local d = scoring.distance(other, worm)
            if not away or d < away then enemy, away = other, d end
        end
        if not enemy then
            self.note = "no enemy"
            return 0
        end
        -- Of the floor round that enemy, the spot nearest to this worm.
        -- The enemy is itself an obstacle in the nav data, so the search starts from standing room on either side of it.
        local spot, near
        for _, side in ipairs(M.beside) do
            local start = nav.stand({ x = math.floor(enemy.x) + side, y = math.floor(enemy.y) - M.beside_up })
            if start and math.abs(start.y - enemy.y) <= M.beside_drop then
                local spots = nav.reach(start, { seconds = M.around_seconds }).ground:spots(8)
                spots[#spots + 1] = start
                for _, s in ipairs(spots) do
                    local d = scoring.distance(s, worm)
                    if not near or d < near then spot, near = s, d end
                end
            end
        end
        if not spot then
            self.note = "no floor round worm " .. enemy.id
            return 0
        end
        if near < M.min_distance then
            self.note = string.format("already %d px from the floor round worm %d", math.floor(near), enemy.id)
            return 0
        end
        local dx, dy = spot.x - worm.x, spot.y - worm.y
        if math.abs(dx) < M.min_across then
            self.note = string.format("the floor round worm %d is above or below, and the torch digs across", enemy.id)
            return 0
        end
        -- The angle from its tangent, by the series for small angles, as the torch only takes shallow ones.
        local rise = math.max(-M.max_rise, math.min(M.max_rise, -dy / math.max(math.abs(dx), 1)))
        local slope = rise * (1 - rise * rise / 3) * 57.3
        self.plan = { spot = spot, enemy = enemy, facing = dx < 0 and -1 or 1, aim = 0.5 + slope / 180 }
        self.note = string.format("dig %s toward %d,%d by worm %d, %d px away, aim %.2f", dx < 0 and "left" or "right", spot.x, spot.y, enemy.id, math.floor(near), self.plan.aim)
        return 0.5
    end

    function E:build()
        local plan = self.plan
        return {
            initial = "ready",
            states = {
                ready = pause.state(pause.before_action, "light"),
                light = {
                    enter = function() plan.tries = 0 end,
                    update = function(t)
                        local ok, why = ai.use(t.worm, M.weapon, { aim = plan.aim, facing = plan.facing })
                        if ok then
                            plan.from = { x = math.floor(t.worm.x), y = math.floor(t.worm.y) }
                            return "dig"
                        end
                        plan.tries = plan.tries + 1
                        if why ~= "busy" or plan.tries >= 25 then
                            t.result = M.weapon .. " refused (" .. tostring(why) .. ")"
                            return "finish"
                        end
                    end,
                },
                -- Digging: put out once the worm is level with the spot; the torch also goes out by itself.
                dig = {
                    enter = function() plan.frames = 0 end,
                    update = function(t)
                        plan.frames = plan.frames + 1
                        local digging = ai.is_digging(t.worm)
                        local there = (plan.spot.x - t.worm.x) * plan.facing <= M.arrive
                        if digging and (there or plan.frames >= M.max_frames) then ai.stop_digging(t.worm) end
                        if plan.frames < 5 or digging then return end
                        t.ok = scoring.distance(plan.from, t.worm) >= M.min_dug
                        t.result = string.format("dug from %d,%d to %d,%d in %d frames, toward %d,%d by worm %d", plan.from.x, plan.from.y, math.floor(t.worm.x), math.floor(t.worm.y),
                            plan.frames, plan.spot.x, plan.spot.y, plan.enemy.id)
                        return "finish"
                    end,
                },
            },
        }
    end

    return E
end

return M
