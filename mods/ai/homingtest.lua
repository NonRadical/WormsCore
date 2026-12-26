-- Homing test: each turn one of the homing weapons is marked on an enemy and fired, and each frame of its flight is compared with the model's.
-- Lines start with HOMING: "fire", "parted" (the first frame real and model are over 2 px apart), "end" (how far apart they end, and how far from the marker).
-- Even rounds fire the solver's shot (ai.homing_shot), odd rounds a fixed aim up and toward the enemy.

local M = {}

local weapons = { "homing_missile", "homing_pigeon", "magic_bullet" }
local aims = { 0.85, 0.7, 0.95, 0.6 }
local turn, wait, fired = 0, 0, false
local flight
M.verbose = ai.arg("wkshot") == "frames"

local function finish()
    if not flight or flight.done then return end
    flight.done = true
    local last, target = flight.last, flight.target
    local model = flight.path[math.min(flight.frames, #flight.path)]
    local off = last and math.sqrt((last.x - target.x) * (last.x - target.x) + (last.y - target.y) * (last.y - target.y)) or -1
    local apart = last and model and math.sqrt((last.x - model.x) * (last.x - model.x) + (last.y - model.y) * (last.y - model.y)) or -1
    wa.log(string.format("HOMING end turn %d %s (%s): %d frames (model %d), parted at %s, %.1f px apart at the end, %.0f px from the marker%s", flight.turn, flight.weapon, flight.how, flight.frames,
        #flight.path, tostring(flight.parted or "-"), apart, off, flight.plan and string.format(", planned miss %.0f", flight.plan.miss) or ""))
end

wa.on.missile_frame(function(m)
    if m.phase ~= "post" or not flight or flight.done then return end
    if not flight.id then flight.id = m.id end
    if m.id ~= flight.id then return end
    flight.frames = flight.frames + 1
    flight.last = { x = m.x, y = m.y }
    local model = flight.path[flight.frames]
    if M.verbose then wa.log(string.format("HOMING m %d %.3f %.3f %.4f %.4f model %s", flight.frames, m.x, m.y, m.vx, m.vy, model and string.format("%.3f %.3f", model.x, model.y) or "-")) end
    if model and not flight.parted and math.abs(model.x - m.x) + math.abs(model.y - m.y) > 2 then
        flight.parted = flight.frames
        wa.log(string.format("HOMING parted turn %d frame %d: real %.2f,%.2f speed %.3f,%.3f, model %.2f,%.2f", flight.turn, flight.frames, m.x, m.y, m.vx, m.vy, model.x, model.y))
    end
end)

function M.on_turn(worm)
    finish()
    turn = turn + 1
    wait, fired = 60, false
    if turn == 1 then
        for _, name in ipairs(weapons) do
            local h = ai.homing(name)
            wa.log(string.format("HOMING weapon %s: arms in %d frames, homes for %d, avoids land %s, charged %s, power %.2f", name, h.arm_frames, h.homing_frames, tostring(h.avoids_land), tostring(h.charged), h.power))
        end
    end
end

function M.on_frame(worm)
    wait = wait - 1
    if wait > 0 or fired or not nav.ready() then return end
    fired = true
    local weapon = weapons[(turn - 1) % #weapons + 1]
    local target, best
    for _, other in ipairs(wa.worms.all()) do
        if other.team ~= worm.team then
            local d = math.abs(other.x - worm.x) + math.abs(other.y - worm.y)
            if not best or d < best then best, target = d, { x = math.floor(other.x), y = math.floor(other.y) } end
        end
    end
    if not target then return end
    worm:ammo(weapon, { set = 1 })
    local solved = math.floor((turn - 1) / #weapons) % 2 == 1
    local shot, plan = { aim = aims[(turn - 1) % #aims + 1], power = 0.7, facing = target.x < worm.x and -1 or 1 }, nil
    local took = 0
    if solved then
        local started = ai.clock_ms()
        plan = ai.homing_shot(worm, target, { weapon = weapon })
        took = ai.clock_ms() - started
        if plan then shot = { aim = plan.aim, power = plan.power, facing = plan.facing } end
    end
    local charged = ai.homing(weapon).charged
    local path = ai.homing_path(worm, { weapon = weapon, marker = target, aim = shot.aim, power = shot.power, facing = shot.facing })
    local set, set_why = ai.target(worm, weapon, target)
    local ok, why = ai.use(worm, weapon, { aim = shot.aim, facing = shot.facing, power = charged and shot.power or nil })
    flight = { turn = turn, weapon = weapon, target = target, frames = 0, path = path or {}, plan = plan, how = solved and (plan and "solved" or "no solution") or "fixed" }
    wa.log(string.format("HOMING fire turn %d %s (%s) aim %.4f power %.2f facing %d at %d,%d from %.1f,%.1f: target %s %s, use %s %s; solve %.1f ms%s", turn, weapon, flight.how, shot.aim, shot.power,
        shot.facing, target.x, target.y, worm.x, worm.y, tostring(set), tostring(set_why), tostring(ok), tostring(why), took,
        plan and string.format(", plan %d frames to %d,%d miss %.0f homed %s timed out %s", plan.frames, plan.x, plan.y, plan.miss, tostring(plan.homed), tostring(plan.timed_out)) or ""))
end

return M
