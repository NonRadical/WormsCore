-- Action "clear": a gun as a digging tool, for a worm shut in that can neither shoot, walk, dig nor blast its way toward an enemy.
-- The worm stays where it is and fires at the land between it and the nearest enemy; the bullets open a channel and cost the shooter nothing.
-- Measured with uzitest.lua: one use opens the land some 25 to 40 px deep; the uzi's channel is about 16 px high, the minigun's about 30, two shotgun shots' about 40.
-- An action is a module with usable(turn) and evaluator(turn).

local pause = require("pause")
local scoring = require("scoring")
local worms = require("worms")

local M = { name = "clear" }

M.guns = { "minigun", "shotgun", "uzi", "handgun" } -- Widest channel first.
M.presses = { minigun = 1, shotgun = 2, uzi = 1, handgun = 3 } -- Times fire is pressed in a turn.
M.press_every = 40   -- Frames between presses.
M.from = 6           -- Pixels from the worm the look for land begins.
M.keep = { shotgun = 30 } -- Pixels of air a gun needs in front: a shotgun shot at land 6, 16 and 24 px off cost the shooter 25, 16 and 11 health, at 28 px none.
M.keep_other = 20    -- The same for the other guns: bullets into land 10 to 16 px off cost 2 or 3 health, at 18 px none.
M.fan = { 0, 0.06, -0.06, 0.12, -0.12, 0.18, -0.18, 0.25, -0.25 } -- Aims tried, as turns away from the aim at the enemy.
M.range = 120        -- Land further than this along the aim is not worth the bullets.
M.step = 2           -- Pixels between the points of the line that are looked at.
M.depth = 60         -- Pixels past the first land the bullets may reach.
M.ally_clear = 40    -- Pixels the line of fire keeps from a team mate.
M.drum_clear = 45    -- Pixels it keeps from an oil drum.
M.min_aim, M.max_aim = 0.25, 0.75 -- The steepest the gun is aimed down and up.
M.value = 0.5        -- What a channel toward the enemy is worth.
M.max_frames = 260   -- The firing is given up after this long.

-- The gun the worm has, widest first.
local function gun_of(worm)
    for _, name in ipairs(M.guns) do
        if worm:ammo(name) ~= 0 then return name end
    end
    return nil
end

function M.usable(turn)
    -- "wkai=brain-clear" leaves the worm one gun each turn, a different one each time.
    if ai.arg("wkai") == "brain-clear" and not turn.clear_given then
        turn.clear_given = true
        for i, name in ipairs(M.guns) do turn.worm:ammo(name, { set = i == (turn.number or 0) % #M.guns + 1 and 1 or 0 }) end
    end
    if not gun_of(turn.worm) then return false, "no gun" end
    return true
end

-- How far a point is from the stretch between two others.
local function off_line(p, a, b)
    local dx, dy = b.x - a.x, b.y - a.y
    local along = ((p.x - a.x) * dx + (p.y - a.y) * dy) / math.max(1, dx * dx + dy * dy)
    along = math.max(0, math.min(1, along))
    return scoring.distance(p, { x = a.x + dx * along, y = a.y + dy * along })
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
        local dx, dy = enemy.x - worm.x, enemy.y - worm.y
        local facing = dx < 0 and -1 or 1
        local gun = gun_of(worm)
        local keep = M.keep[gun] or M.keep_other
        local base = math.max(M.min_aim, math.min(M.max_aim, 0.5 + wa.math.atan(-dy, math.abs(dx)) / 3.14159265))
        local allies = {}
        local traits = turn.profile and turn.profile.traits
        if not (traits and traits.friendly_fire == 0) then allies = worms.allies(worm) end
        local drums = scoring.explosives()
        -- The aim at the enemy first, then ones further and further off it: the first with land far enough off to be safe and nothing of ours by the line.
        local aim, first, ux, uy, why
        for _, turned in ipairs(M.fan) do
            local try = base + turned
            if try >= M.min_aim and try <= M.max_aim then
                local angle = (try - 0.5) * 3.14159265
                local tx, ty = facing * wa.math.cos(angle), -wa.math.sin(angle)
                local land
                for run = M.from, math.min(M.range, away), M.step do
                    if nav.solid(math.floor(worm.x + tx * run), math.floor(worm.y + ty * run)) then
                        land = run
                        break
                    end
                end
                local problem
                if not land then
                    problem = "no land on the line"
                elseif land < keep then
                    problem = string.format("the land is %d px off, too near for the %s", land, gun)
                else
                    local from = { x = worm.x, y = worm.y }
                    local to = { x = worm.x + tx * (land + M.depth), y = worm.y + ty * (land + M.depth) }
                    for _, drum in ipairs(drums) do
                        if off_line(drum, from, to) < M.drum_clear then problem = "an oil drum or a mine is by the line of fire" end
                    end
                    for _, ally in ipairs(allies) do
                        if off_line(ally, from, to) < M.ally_clear then problem = string.format("team mate %d is by the line of fire", ally.id) end
                    end
                end
                if not problem then
                    aim, first, ux, uy = try, land, tx, ty
                    break
                end
                why = why or problem
            end
        end
        if not aim then
            self.note = string.format("no line toward worm %d to fire along: %s", enemy.id, why or "no aim in range")
            return 0
        end
        self.plan = { gun = gun, aim = aim, facing = facing, first = first, enemy = enemy, ux = ux, uy = uy }
        self.info = { gun = gun, aim = aim, facing = facing, first = first, enemy = enemy }
        self.note = string.format("fire the %s %s at the land %d px off (aim %.2f), toward worm %d", gun, facing < 0 and "left" or "right", first, aim, enemy.id)
        return M.value
    end

    function E:build()
        local plan = self.plan
        return {
            initial = "ready",
            states = {
                ready = pause.state(pause.before_action, "fire"),
                -- Fire is pressed as often as the gun takes; a gun that starts the retreat is done.
                fire = {
                    enter = function() plan.frames, plan.pressed, plan.next = 0, 0, 0 end,
                    update = function(t)
                        plan.frames = plan.frames + 1
                        local retreat = ai.turn_status():is_in_retreat_time()
                        if not retreat and plan.pressed < (M.presses[plan.gun] or 1) and plan.frames >= plan.next then
                            local ok, why = ai.use(t.worm, plan.gun, { aim = plan.aim, facing = plan.facing })
                            if ok then
                                plan.pressed, plan.next = plan.pressed + 1, plan.frames + M.press_every
                            elseif why ~= "busy" or plan.frames >= M.max_frames then
                                t.ok = plan.pressed > 0
                                t.result = string.format("%s refused (%s) after %d presses", plan.gun, tostring(why), plan.pressed)
                                return "finish"
                            end
                        end
                        local done = plan.pressed >= (M.presses[plan.gun] or 1) and plan.frames >= plan.next
                        if not (retreat and plan.frames >= plan.next) and not done and plan.frames < M.max_frames then return end
                        if not nav.ready() and plan.frames < M.max_frames then return end
                        -- How far the land in front has gone.
                        local now
                        for run = M.from, M.range + M.depth, M.step do
                            if nav.solid(math.floor(t.worm.x + plan.ux * run), math.floor(t.worm.y + plan.uy * run)) then
                                now = run
                                break
                            end
                        end
                        t.ok = plan.pressed > 0
                        self.info.now = now
                        t.result = string.format("fired the %s %d times at land %d px off, toward worm %d: the land there now starts %s px off", plan.gun, plan.pressed, plan.first, plan.enemy.id, now and tostring(now) or "over " .. (M.range + M.depth))
                        return "finish"
                    end,
                },
            },
        }
    end

    return E
end

return M
