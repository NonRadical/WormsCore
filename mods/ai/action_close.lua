-- Action "close": an attack on an enemy the worm can walk right up to: the baseball bat, the fire punch, the dragon ball, or the uzi from a little further off.
-- For a worm too near an enemy for anything that explodes: none of these has a blast that reaches the worm itself.
-- Measured with meleetest.lua, an enemy on level ground in front of the worm: the bat takes 30 health at 10 to 30 px, the fire punch 30 at 14 and 22 px and none at 30,
-- the dragon ball 30 at 10 to 44 px, the uzi 15 to 50 at 22 to 90 px; an uzi fired at a worm 10 or 14 px off cost the shooter 3 or 4 health and took only 5, and one at 24 px in a match did the same.
-- An action is a module with usable(turn) and evaluator(turn).

local pause = require("pause")
local recover = require("recover")
local scoring = require("scoring")
local worms = require("worms")

local M = { name = "close" }

-- Each weapon: the gaps across it hits at, how far the enemy may be above or below, what it takes, and how often fire may be pressed.
M.weapons = {
    { name = "baseball_bat", near = 8, far = 26, level = 8, damage = 30, presses = 2 },
    { name = "fire_punch", near = 8, far = 20, level = 8, damage = 30, presses = 2 },
    { name = "dragon_ball", near = 8, far = 40, level = 6, damage = 30, presses = 2 },
    { name = "uzi", near = 30, far = 90, damage = 30, presses = 1, gun = true },
}
M.look = 110         -- Pixels from an enemy within which reachable spots are looked at.
M.per_frame = 12     -- Spots rated in one frame.
M.spot_step = 6      -- Pixels between the spots of the reach that are tried.
M.walk_share = 0.6   -- Part of the turn time left the walk to the spot may take.
M.full_damage = 50   -- Health taken at which the attack is worth the most.
M.kill_value = 1     -- What an attack that takes all the enemy has left is worth.
M.walk_cost = 0.15   -- Share of its worth an attack at the far end of the walk loses.
M.ally_near = 30     -- Pixels a team mate must be from the enemy for the bat, the punch or the ball.
M.line_clear = 25    -- Pixels the uzi's line keeps from a team mate,
M.drum_clear = 45    -- and from an oil drum or a mine, which no weapon here is used beside.
M.min_aim, M.max_aim = 0.3, 0.7 -- The steepest the uzi is aimed down and up.
M.press_every = 60   -- Frames a press is given to start the retreat before fire is pressed again.
M.max_frames = 260   -- The attack is given up after this long.
M.retreat_percent = 80 -- Share of the retreat time the walk away may take.

function M.usable(turn)
    -- "wkai=brain-melee" hands out one of the weapons each turn, a different one each time.
    if (ai.arg("wkai") == "brain-melee" or ai.arg("wkai") == "closetest") and not turn.close_given then
        turn.close_given = true
        for i, weapon in ipairs(M.weapons) do turn.worm:ammo(weapon.name, { set = i == (turn.number or 0) % #M.weapons + 1 and 1 or 0 }) end
    end
    for _, weapon in ipairs(M.weapons) do
        if turn.worm:ammo(weapon.name) ~= 0 then return true end
    end
    return false, "no close-range weapon"
end

-- How far a point is from the stretch between two others.
local function off_line(p, a, b)
    local dx, dy = b.x - a.x, b.y - a.y
    local along = ((p.x - a.x) * dx + (p.y - a.y) * dy) / math.max(1, dx * dx + dy * dy)
    along = math.max(0, math.min(1, along))
    return scoring.distance(p, { x = a.x + dx * along, y = a.y + dy * along })
end

-- Whether a weapon used from a spot hits an enemy without anything of the worm's own in the way: the aim and side, or nil and why not.
local function strike(weapon, from, enemy, allies)
    local dx, dy = enemy.x - from.x, enemy.y - from.y
    local facing = dx < 0 and -1 or 1
    local aim = 0.5
    if weapon.gun then
        local away = math.sqrt(dx * dx + dy * dy)
        if away < weapon.near or away > weapon.far then return nil, "range" end
        aim = 0.5 + wa.math.atan(-dy, math.abs(dx)) / 3.14159265
        if aim < M.min_aim or aim > M.max_aim then return nil, "range" end
        for _, ally in ipairs(allies) do
            if off_line(ally, from, enemy) < M.line_clear then return nil, "ally" end
        end
    else
        if math.abs(dx) < weapon.near or math.abs(dx) > weapon.far or math.abs(dy) > weapon.level then return nil, "range" end
        for _, ally in ipairs(allies) do
            if scoring.distance(ally, enemy) < M.ally_near then return nil, "ally" end
        end
    end
    for _, thing in ipairs(scoring.explosives()) do
        if off_line(thing, from, enemy) < M.drum_clear then return nil, "drum" end
    end
    -- Looked at from the enemy, whose own body is in the land and would hide it from the other end.
    if not nav.sees(enemy, from) then return nil, "land" end
    return aim, facing
end

function M.evaluator(turn)
    local E = { plan = nil, note = "" }

    -- The first call lists the spots near an enemy; the next ones rate a few each.
    function E:evaluate()
        if self.spots then return self:rate() end
        local worm = turn.worm
        self.have = {}
        for _, weapon in ipairs(M.weapons) do
            if worm:ammo(weapon.name) ~= 0 then self.have[#self.have + 1] = weapon end
        end
        local reach = nav.reach(worm, { seconds = ai.turn_status():time_remaining() * M.walk_share })
        local spots = reach.ground:spots(M.spot_step)
        local here = nav.stand(worm)
        if here then
            here.frames = 0
            spots[#spots + 1] = here
        end
        local near = {}
        for _, s in ipairs(spots) do
            for _, enemy in ipairs(turn.enemies) do
                if scoring.distance(s, enemy) <= M.look then
                    near[#near + 1] = s
                    break
                end
            end
        end
        self.reach, self.spots, self.next, self.why, self.best = reach, near, 1, {}, nil
        local traits = turn.profile and turn.profile.traits
        self.allies = traits and traits.friendly_fire == 0 and {} or worms.allies(worm)
        self.frames = math.max(1, ai.turn_status():time_remaining() * 50 * M.walk_share)
        self.info = { spots = #near }
        if #near == 0 then
            self.quiet = true
            self.note = "no enemy within reach of a walk"
            return 0
        end
        return nil
    end

    function E:rate()
        local worm = turn.worm
        for i = self.next, math.min(#self.spots, self.next + M.per_frame - 1) do
            local from = self.spots[i]
            for _, enemy in ipairs(turn.enemies) do
                if scoring.distance(from, enemy) <= M.look then
                    for _, weapon in ipairs(self.have) do
                        local aim, facing = strike(weapon, from, enemy, self.allies)
                        if aim then
                            local value = enemy.hp <= weapon.damage and M.kill_value or math.min(1, weapon.damage / M.full_damage)
                            value = value * (1 - M.walk_cost * math.min(1, (from.frames or 0) / self.frames))
                            if not self.best or value > self.best then
                                self.best = value
                                self.plan = { reach = self.reach, from = from, enemy = enemy, weapon = weapon, aim = aim, facing = facing, stay = scoring.distance(from, worm) < 4 }
                            end
                        else
                            self.why[facing] = (self.why[facing] or 0) + 1
                        end
                    end
                end
            end
        end
        self.next = self.next + M.per_frame
        if self.next <= #self.spots then return nil end
        local plan = self.plan
        if not plan then
            local counts = {}
            for _, name in ipairs({ "range", "land", "ally", "drum" }) do
                if self.why[name] then counts[#counts + 1] = name .. " " .. self.why[name] end
            end
            self.info.why = self.why
            self.note = string.format("no attack from %d spots near an enemy (%s)", #self.spots, table.concat(counts, ", "))
            return 0
        end
        self.info.from, self.info.enemy, self.info.weapon = plan.from, plan.enemy, plan.weapon.name
        self.note = string.format("%s %d,%d, then %s worm %d at %d,%d, %d px off (%d health of %d)", plan.stay and "from" or "walk to", plan.from.x, plan.from.y, plan.weapon.name, plan.enemy.id,
            math.floor(plan.enemy.x), math.floor(plan.enemy.y), math.floor(scoring.distance(plan.from, plan.enemy)), plan.weapon.damage, plan.enemy.hp)
        return self.best
    end

    function E:build()
        local plan = self.plan
        local function used(t)
            return string.format("used %s from %d,%d on worm %d (%d px off, health %d to %d)", plan.weapon.name, plan.at.x, plan.at.y, plan.enemy.id, math.floor(plan.gap), plan.health, plan.enemy.hp or 0)
        end
        return {
            initial = "go",
            states = {
                -- Walking up to the enemy.
                go = {
                    enter = function() if not plan.stay then plan.move = plan.reach.ground:move_to(plan.from, { within = 1, face = plan.enemy }) end end,
                    update = function(t)
                        if not plan.move or plan.move.status == "done" then return "ready" end
                        if not plan.move.running then return recover.failed(t, M.name, "walk to the enemy " .. plan.move.status .. " (" .. tostring(plan.move.reason) .. ")", plan.move) end
                    end,
                },
                ready = pause.state(pause.before_action, "attack"),
                -- The attack is checked again from where the worm really stands; fire is pressed until the retreat time starts.
                attack = {
                    enter = function() plan.frames, plan.pressed, plan.next = 0, 0, 0 end,
                    update = function(t)
                        plan.frames = plan.frames + 1
                        local retreat = ai.turn_status():is_in_retreat_time()
                        if plan.pressed == 0 then
                            if not nav.ready() then return end
                            local at = { x = math.floor(t.worm.x), y = math.floor(t.worm.y) }
                            local traits = t.profile and t.profile.traits
                            local aim, facing = strike(plan.weapon, at, plan.enemy, traits and traits.friendly_fire == 0 and {} or worms.allies(t.worm))
                            if not aim then
                                -- The rest of the turn is planned again from here, without this action.
                                t.gave_up = t.gave_up or {}
                                t.gave_up[M.name] = true
                                t.note = string.format("close: worm %d cannot be hit from %d,%d, where the worm ended up (%s)", plan.enemy.id, at.x, at.y, tostring(facing))
                                wa.log(string.format("BRAIN turn %d: %s, planning again", t.number or 0, t.note))
                                return "await_ready"
                            end
                            plan.at, plan.aim, plan.facing, plan.health, plan.gap = at, aim, facing, plan.enemy.hp, scoring.distance(at, plan.enemy)
                        end
                        if not retreat and plan.pressed < plan.weapon.presses and plan.frames >= plan.next and (plan.pressed == 0 or plan.enemy.hp == plan.health) then
                            local ok, why = ai.use(t.worm, plan.weapon.name, { aim = plan.aim, facing = plan.facing, power = 1 })
                            if ok then
                                plan.pressed, plan.next = plan.pressed + 1, plan.frames + M.press_every
                                t.ok = true
                                t.result = string.format("used %s on worm %d but the turn ended before the retreat did", plan.weapon.name, plan.enemy.id)
                            elseif why ~= "busy" or plan.frames >= M.max_frames then
                                t.result = string.format("%s refused (%s)", plan.weapon.name, tostring(why))
                                return "finish"
                            end
                        end
                        if retreat and plan.pressed > 0 then return "watch" end
                        if plan.frames >= M.max_frames then
                            t.result = used(t) .. "; no retreat time followed"
                            return "finish"
                        end
                    end,
                },
                watch = pause.state(pause.after_action, "retreat"),
                -- Once the retreat time runs: walk to the best scoring spot it allows.
                retreat = {
                    enter = function() plan.waited = 0 end,
                    update = function(t)
                        if plan.retreat_move then
                            if plan.retreat_move.running then return end
                            t.result = used(t) .. (plan.retreat_move.status == "done" and " and reached the retreat spot"
                                or " but the retreat " .. plan.retreat_move.status .. " (" .. tostring(plan.retreat_move.reason) .. ")")
                            return "finish"
                        end
                        plan.waited = plan.waited + 1
                        if not nav.ready() then
                            if plan.waited > 100 then
                                t.result = used(t) .. " and stayed"
                                return "finish"
                            end
                            return
                        end
                        local reach = nav.reach(t.worm, { seconds = ai.turn_status():time_remaining() * M.retreat_percent / 100 })
                        local spot = scoring.best(reach.ground:spots(8), worms.enemies(t.worm))
                        if not spot or scoring.distance(spot, t.worm) < 4 then
                            t.result = used(t) .. " and stayed"
                            return "finish"
                        end
                        plan.retreat_move = reach.ground:move_to(spot)
                    end,
                },
            },
        }
    end

    return E
end

return M
