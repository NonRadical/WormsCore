-- Action "ledge_drop": walk to a ledge, let dynamite or a mine go over it, and get clear.
-- A thing let go by a standing worm leaves at a fixed small speed, 54 degrees up to the side the worm faces, bounces and lies where it stops (ai.drop flies it as the game does).
-- An action is a module with usable(turn) and evaluator(turn).

local pause = require("pause")
local recover = require("recover")
local scoring = require("scoring")
local worms = require("worms")

local M = { name = "ledge_drop" }

-- Each weapon: what its blast takes at its middle, and for a mine how near an enemy it must lie to go off under it.
M.weapons = {
    { name = "dynamite", damage = 75 },
    { name = "mine", damage = 50, trigger = 35 },
}
M.per_frame = 4        -- Ledges rated in one frame.
M.walk_share = 0.6     -- Part of the turn time left the walk to the ledge may take.
M.min_depth = 12       -- Pixels a ledge must drop for a thing to be let go over it.
M.full_damage = 75     -- Health taken, less what it costs the worm's own side, at which the drop is worth the most.
M.min_net = 20         -- Less than this is not worth a dynamite.
M.kill_bonus = 25      -- Counted on top for an enemy the blast takes all the health of.
M.ally_weight = 1.5    -- A team mate's loss counts this much against an enemy's,
M.self_weight = 2      -- and the worm's own this much.
M.walk_cost = 0.15     -- Share of its worth a drop at the far end of the walk loses.
M.chain = 110          -- Pixels from the blast within which it sets off an oil drum or a mine.
M.off_plan = 25        -- Pixels the drop may end from the plan when flown again from where the worm really stands.
M.at_ledge = 3         -- Columns from the ledge the worm may stand to let go.
M.max_frames = 150     -- The drop is given up after this long.
M.retreat_percent = 80 -- Share of the retreat time the walk away may take.

function M.usable(turn)
    -- "wkai=brain-ledge" keeps both weapons in stock.
    if ai.arg("wkai") == "brain-ledge" then
        for _, weapon in ipairs(M.weapons) do
            if turn.worm:ammo(weapon.name) == 0 then turn.worm:ammo(weapon.name, { set = 1 }) end
        end
    end
    for _, weapon in ipairs(M.weapons) do
        if turn.worm:ammo(weapon.name) ~= 0 then return true end
    end
    return false, "nothing to drop"
end

-- What a weapon's blast at a place takes from every worm of a list, counting no more than a worm has, and a bonus for each it kills.
local function toll(weapon, at, list, bonus)
    local sum = 0
    for _, worm in ipairs(list) do
        local loss = scoring.blast(weapon.damage, at, worm)
        if loss > 0 then sum = sum + math.min(loss, worm.hp or loss) + (bonus and loss >= (worm.hp or 1e9) and bonus or 0) end
    end
    return sum
end

-- Where the worm goes after the drop: the best spot clear of the blast, else the one furthest from it.
local function retreat_spot(spots, enemies, weapon, rest)
    local radius = scoring.reach_of(weapon.damage)
    local spot = scoring.best(spots, enemies, function(s) return scoring.distance(s, rest) >= radius end)
    if spot then return spot end
    local far, away
    for _, s in ipairs(spots) do
        local d = scoring.distance(s, rest)
        if not away or d > away then far, away = s, d end
    end
    return far
end

function M.evaluator(turn)
    local E = { plan = nil, note = "", info = {} }
    local retreat_seconds = math.max(ai.turn_status():retreat_time(false) or 3, 1) * M.retreat_percent / 100

    function E:evaluate()
        if self.ledges then return self:rate() end
        local worm = turn.worm
        self.have = {}
        for _, weapon in ipairs(M.weapons) do
            if worm:ammo(weapon.name) ~= 0 then self.have[#self.have + 1] = weapon end
        end
        local left = ai.turn_status():time_remaining()
        local reach = nav.reach(worm, { seconds = left * M.walk_share })
        local ledges = {}
        for _, ledge in ipairs(reach.ground:ledges()) do
            if ledge.depth >= M.min_depth then ledges[#ledges + 1] = ledge end
        end
        local traits = turn.profile and turn.profile.traits
        self.allies = traits and traits.friendly_fire == 0 and {} or worms.allies(worm)
        self.looks = not traits or traits.drums
        self.reach, self.ledges, self.next, self.why, self.best = reach, ledges, 1, {}, nil
        self.frames = math.max(1, left * 50 * M.walk_share)
        self.info.ledges = #ledges
        if #ledges == 0 then
            self.quiet = true
            self.note = "no ledge within reach of a walk"
            return 0
        end
        return nil
    end

    function E:try(ledge, weapon)
        local from = { x = ledge.x, y = ledge.y }
        local rest = ai.drop(from, { weapon = weapon.name, facing = ledge.facing })
        if rest.lost then return "water" end
        local hurt = toll(weapon, rest, turn.enemies, M.kill_bonus)
        if weapon.trigger then
            -- A mine only counts when it lies where an enemy sets it off.
            local near
            for _, enemy in ipairs(turn.enemies) do
                if scoring.distance(enemy, rest) <= weapon.trigger then near = true end
            end
            if not near then return "far" end
        end
        if hurt <= 0 then return "far" end
        if self.looks and scoring.explosive_near(rest, M.chain) then return "drum" end
        local after = nav.reach(from, { seconds = retreat_seconds })
        local spots = after.ground:spots(8)
        spots[#spots + 1] = from
        local spot = retreat_spot(spots, turn.enemies, weapon, rest)
        local own = scoring.blast(weapon.damage, rest, spot)
        local net = hurt - M.ally_weight * toll(weapon, rest, self.allies) - M.self_weight * own
        if net < M.min_net then return own > 0 and "self" or "weak" end
        local value = scoring.clamp(net / M.full_damage) * (1 - M.walk_cost * math.min(1, (ledge.frames or 0) / self.frames))
        if not self.best or value > self.best then
            self.best = value
            self.plan = { reach = self.reach, ledge = ledge, from = from, weapon = weapon, rest = { x = rest.x, y = rest.y }, hurt = hurt, own = own, spot = spot,
                stay = scoring.distance(from, turn.worm) < 2 }
        end
        return nil
    end

    function E:rate()
        for i = self.next, math.min(#self.ledges, self.next + M.per_frame - 1) do
            for _, weapon in ipairs(self.have) do
                local why = self:try(self.ledges[i], weapon)
                if why then self.why[why] = (self.why[why] or 0) + 1 end
            end
        end
        self.next = self.next + M.per_frame
        if self.next <= #self.ledges then return nil end
        local plan = self.plan
        if not plan then
            local counts = {}
            for _, name in ipairs({ "far", "water", "weak", "self", "drum" }) do
                if self.why[name] then counts[#counts + 1] = name .. " " .. self.why[name] end
            end
            self.quiet = not (self.why.weak or self.why.self or self.why.drum)
            self.info.why = self.why
            self.note = string.format("no drop from %d ledges (%s)", #self.ledges, table.concat(counts, ", "))
            return 0
        end
        self.info.ledge, self.info.rest, self.info.weapon = plan.ledge, plan.rest, plan.weapon.name
        self.note = string.format("%s %d,%d and let %s go %s over a %s of %d px, to lie at %d,%d: %d health of enemies, %d of its own", plan.stay and "from" or "walk to", plan.ledge.x, plan.ledge.y,
            plan.weapon.name, plan.ledge.facing < 0 and "left" or "right", plan.ledge.kind, plan.ledge.depth, math.floor(plan.rest.x), math.floor(plan.rest.y), plan.hurt, plan.own)
        return self.best
    end

    function E:build()
        local plan = self.plan
        local function dropped()
            return string.format("let %s go at %d,%d over the ledge, to lie at %d,%d", plan.weapon.name, math.floor(plan.at.x), math.floor(plan.at.y), math.floor(plan.rest.x), math.floor(plan.rest.y))
        end
        return {
            initial = "go",
            states = {
                go = {
                    enter = function() if not plan.stay then plan.move = plan.reach.ground:move_to(plan.from, { within = 1, face = { x = plan.from.x + plan.ledge.facing * 20, y = plan.from.y } }) end end,
                    update = function(t)
                        if not plan.move or plan.move.status == "done" then return "ready" end
                        if not plan.move.running then return recover.failed(t, M.name, "walk to the ledge " .. plan.move.status .. " (" .. tostring(plan.move.reason) .. ")", plan.move) end
                    end,
                },
                ready = pause.state(pause.before_action, "drop"),
                -- The drop is flown again from where the worm really stands; then the weapon is let go.
                drop = {
                    enter = function() plan.frames, plan.used = 0, false end,
                    update = function(t)
                        plan.frames = plan.frames + 1
                        if not plan.used then
                            if not nav.ready() then return end
                            local at = { x = t.worm.x, y = t.worm.y }
                            local rest = ai.drop(t.worm, { weapon = plan.weapon.name, facing = plan.ledge.facing })
                            if math.abs(at.x - plan.from.x) > M.at_ledge or rest.lost or scoring.distance(rest, plan.rest) > M.off_plan then
                                -- The rest of the turn is planned again from here, without this action.
                                t.gave_up = t.gave_up or {}
                                t.gave_up[M.name] = true
                                t.note = string.format("ledge_drop: from %d,%d, where the worm ended up, the %s would %s", math.floor(at.x), math.floor(at.y), plan.weapon.name,
                                    rest.lost and "go into the water" or string.format("lie at %d,%d, not %d,%d", math.floor(rest.x), math.floor(rest.y), math.floor(plan.rest.x), math.floor(plan.rest.y)))
                                wa.log(string.format("BRAIN turn %d: %s, planning again", t.number or 0, t.note))
                                return "await_ready"
                            end
                            plan.at, plan.rest = at, { x = rest.x, y = rest.y }
                            local ok, why = ai.use(t.worm, plan.weapon.name, { facing = plan.ledge.facing })
                            if ok then
                                plan.used = true
                                t.ok = true
                                t.result = dropped() .. "; the turn ended before the retreat did"
                            elseif why ~= "busy" or plan.frames >= M.max_frames then
                                t.result = string.format("%s refused (%s)", plan.weapon.name, tostring(why))
                                return "finish"
                            end
                        end
                        if plan.used and ai.turn_status():is_in_retreat_time() then return "watch" end
                        if plan.frames >= M.max_frames then
                            if plan.used then t.result = dropped() .. "; no retreat time followed" else t.result = plan.weapon.name .. " was not let go in time" end
                            return "finish"
                        end
                    end,
                },
                watch = pause.state(pause.after_action, "retreat"),
                -- Once the retreat time runs: the best spot clear of the blast, else the one furthest from it.
                retreat = {
                    enter = function() plan.waited = 0 end,
                    update = function(t)
                        if plan.retreat_move then
                            if plan.retreat_move.running then return end
                            t.result = dropped() .. (plan.retreat_move.status == "done" and " and reached the retreat spot"
                                or " but the retreat " .. plan.retreat_move.status .. " (" .. tostring(plan.retreat_move.reason) .. ")")
                            return "finish"
                        end
                        plan.waited = plan.waited + 1
                        if not nav.ready() then
                            if plan.waited > 100 then
                                t.result = dropped() .. " and stayed"
                                return "finish"
                            end
                            return
                        end
                        local reach = nav.reach(t.worm, { seconds = ai.turn_status():time_remaining() * M.retreat_percent / 100 })
                        local spot = retreat_spot(reach.ground:spots(8), worms.enemies(t.worm), plan.weapon, plan.rest)
                        if not spot or scoring.distance(spot, t.worm) < 4 then
                            t.result = dropped() .. " and stayed"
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
