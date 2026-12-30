-- Action "tunnel": the last resort for a worm that cannot get at anyone: walk as near as the ground allows to the floor round the nearest enemy, then dig the rest of the way with the blow torch.
-- A tunnel is a plan over several turns: the worm keeps the enemy it set out for (M.plans) until it gets there, the enemy moves or dies, or another enemy turns up nearer.
-- A dig only counts when the torch can get to the goal from where it starts and from where it ends: the torch climbs and sinks no steeper than max_rise.
-- A dig is planned with ai.torch, the game's own torch rule run on a copy of the land: how far it gets, where the worm is left and whether it then drops.
-- An action is a module with usable(turn) and evaluator(turn).
-- An evaluator has evaluate(), which returns a score from 0 to 1 and keeps the best plan it found in `plan`, and build(), which makes the execute states from that plan.
-- The torch moves the worm 0.54 px a frame across for 250 frames at most (some 130 px), a third again as steep as the aim; it goes out when no floor is left within 6 px under the worm.
-- The turn clock stands still meanwhile and fire pressed again puts it out; the retreat time follows. torchtest.lua compares the model with the game.

local pause = require("pause")
local recover = require("recover")
local scoring = require("scoring")
local worms = require("worms")

local M = { name = "tunnel" }

M.weapon = "blow_torch"
M.around_seconds = 4 -- The ground an enemy could walk to in this time counts as the ground round it.
M.beside = { -16, 16, -26, 26 } -- Pixels across from the enemy where standing room is looked for.
M.beside_up = 12     -- The look starts this far above the enemy's middle.
M.beside_drop = 30   -- Standing room further than this below or above the enemy is not beside it.
M.min_across = 40    -- Pixels across the spot must be: the torch cannot dig up or down.
M.walk_share = 0.5   -- Part of the turn time left the walk to the digging spot may take.
M.starts = 60        -- The reachable spots nearest to the goal that are tried as the place to dig from.
M.per_frame = 4      -- Spots rated in one frame.
M.min_gain = 15      -- Pixels nearer to the goal the end of the dig must be than the worm is now.
M.reach = 0.5        -- Pixels across the torch digs a frame it burns: 125 px in the usual 5 s.
M.step = 3           -- Pixels between the points of a dig that are looked at.
M.settle = 8         -- Pixels the worm may sink at the end of a dig without it counting as a fall.
M.land_within = 14   -- Pixels up or down the ground found under a fall may be from where the model lands the worm.
M.open_near = 16     -- Open air this far and
M.open_far = 30      -- this far in front of where the torch ran out of floor means the dig came out the far side.
M.min_wall = 12      -- Pixels of a dig's run that must go through land the worm does not fit in,
M.wall_share = 0.2   -- and the least share of the run that must.
M.momentum = 1       -- What carrying on a tunnel from the turn before is worth: more than leaving it half dug by teleport, drill or a flight for cover.
M.momentum_near = 40 -- Pixels a worm may be from the end of its last dig and still be in that tunnel.
M.plans = {}         -- Per worm: the tunnel it is digging: the enemy's id, where that enemy stood and where the worm's last dig ended.
M.goal_moved = 60    -- Pixels the enemy may have moved since before the tunnel is planned afresh.
M.nearer_share = 0.5 -- Another enemy at this share of the distance to the tunnel's enemy takes its place.
M.miss_under = 15    -- Pixels under the goal the torch's steepest climb may arrive and still open the floor there,
M.miss_over = 40     -- and pixels over it the steepest descent may arrive.
M.arrive = 30        -- Pixels from the goal within which a dig has arrived.
M.carry_gain = 3     -- Pixels nearer the goal a dig that carries on a tunnel must end.
M.full_gain = 100    -- Pixels nearer the goal at which a dig is worth the most.
M.least = 0.15       -- What a dig that only just gains is worth,
M.most = 0.5         -- and one that gains the full distance.
M.drum_clear = 30    -- Pixels the line of the dig keeps from an oil drum or a mine.
M.walkable = 12      -- Pixels: a reachable spot this near the goal means the goal can be walked to.
M.out_bonus = 40     -- Pixels a dig that comes out the far side ranks as nearer the goal than it ends.
M.feet = 10          -- Pixels under a worm's position where what it stands on is looked at.
M.perch = 5          -- An obstacle this near that point is what the worm stands on.
M.ally_clear = 22    -- Pixels the dig keeps from a team mate above, below or behind the worm.
M.ally_ahead = 36    -- Pixels it keeps from one in front: the flame burns 12 px ahead of the worm and one 13 px past a dig's end lost 22 health.
M.ally_behind = 6    -- A team mate further than this behind the worm is out of the torch's way.
M.safe_fall = 100    -- Pixels the worm may fall out of a dig: under the highest drop that costs health.
M.fall_across = 10   -- Ground further than this to the side is not under the worm.
M.min_dug = 10       -- Pixels moved under which the dig counts as failed.
M.min_distance = 50  -- Pixels: with the floor round the enemy nearer than this, the dig goes at the enemy itself.
M.direct_min = 14    -- Pixels across from the enemy under which there is nothing left to dig.
M.max_rise = 0.36    -- The steepest the torch is aimed, as rise over run (20 degrees).
M.max_frames = 50    -- The dig is given up this long after the torch should have gone out.
M.taken_near = 90    -- Pixels from a team mate in the middle of its own tunnel within which no other worm starts a dig: it would walk the tunnel and find the mate in its way.

function M.usable(turn)
    if (turn.free_torch or ai.arg("wkai") == "allytest") and turn.worm:ammo(M.weapon) == 0 then turn.worm:ammo(M.weapon, { set = 1 }) end
    if turn.worm:ammo(M.weapon) == 0 then return false, "no blow torch" end
    if turn.gave_up and turn.gave_up.tunnel then return false, "had no dig from the spot it went to" end
    return true
end

-- The worms a dig keeps away from: team mates, and enemies too, since the torch is for getting to an enemy and not for burning it.
local function allies_minded(turn)
    local list = worms.allies(turn.worm)
    for _, enemy in ipairs(worms.enemies(turn.worm)) do list[#list + 1] = enemy end
    return list
end

-- Whether the torch can get from a spot to the goal: the steepest it climbs or sinks must arrive by the goal's height; nil and the reason when not.
local function in_reach(from, goal, min_across)
    local dx, dy = goal.x - from.x, goal.y - from.y
    local across = math.abs(dx)
    if across < math.max(min_across, 1) then
        -- Already at the goal's column: fine when at its height, else it lies above or below.
        if across < M.arrive and dy >= -M.miss_under and dy <= M.miss_over then return true end
        return nil, "across"
    end
    local rise = math.max(-M.max_rise, math.min(M.max_rise, -dy / across))
    local miss = from.y - rise * across - goal.y
    if miss > M.miss_under then return nil, "above" end
    if miss < -M.miss_over then return nil, "below" end
    return true
end

-- The aim that gives the torch a rise over run.
-- The torch moves the worm 0.54 px across and 0.432 px times the sine of its angle up each frame, and its angle is a third again as steep as the aim's.
local function aim_for(rise)
    local sine = rise / 0.8
    -- The angle from its sine, by the series for small angles, in half turns.
    return 0.5 + sine * (1 + sine * sine / 6) * 0.75 / 3.14159265
end

-- Why a heading gives no dig, as the notes and repro records name it.
M.reasons = {
    across = "the goal is above or below, not across",
    above = "the goal is higher than the torch can climb to",
    below = "the goal is lower than the torch can dig down to",
    astray = "the dig would end where the torch cannot go on to the goal",
    perch = "the spot rests on a worm or drum, not on land",
    ally = "a worm is in the torch's way",
    taken = "a team mate is digging a tunnel there",
    air = "the torch would go out at once, with no floor left under the worm",
    open = "the way is open: the torch would dig through next to no land",
    blocked = "the worm would not fit where the torch moves it",
    drop = "the dig ends over a drop",
    drum = "an oil drum or a mine is in the way",
    no_gain = "the dig would end no nearer",
    no_model = "the game's dig shapes could not be read",
}

-- Whether a worm that drops out of a dig at a point comes down on ground away from water and hazards.
local function safe_landing(x, y)
    local spot = nav.spot({ x = x, y = y })
    return spot and math.abs(spot.x - x) <= M.fall_across and math.abs(spot.y - y) <= M.land_within and not spot.wet and not spot.hazard
end

-- How far along a modelled dig the worm may go before it comes too near an oil drum or a team mate: nil when nothing is in the way, else the run and which it was.
local function clear_run(dig, from, facing, drums, allies)
    for _, p in ipairs(dig.trail) do
        local run = (p.x - from.x) * facing
        -- The dig keeps clear of oil drums, which the torch would set off.
        for _, drum in ipairs(drums) do
            if scoring.distance(drum, p) < M.drum_clear then return run - M.step, "drum" end
        end
        -- The flame burns whoever is in front of the worm, further than the worm itself reaches.
        for _, ally in ipairs(allies) do
            local ahead = (ally.x - p.x) * facing
            local keep = ahead > 0 and M.ally_ahead or M.ally_clear
            if ahead > -M.ally_behind and scoring.distance(ally, p) < keep then return run - M.step, "ally" end
        end
    end
    return nil
end

-- One heading from a spot, by the game's own rule (ai.torch): the dig it gives, or nil and what is wrong with it.
local function model_dig(from, facing, rise, want, drums, allies)
    local aim = aim_for(rise)
    local far = math.min(M.reach * ai.dig_frames(M.weapon), want)
    local dig = ai.torch(from, { facing = facing, aim = aim, run = far })
    if not dig then return nil, "no_model" end
    local stopped
    local cut, why = clear_run(dig, from, facing, drums, allies)
    if cut then
        if cut < M.min_dug then return nil, why end
        -- Dug again to the shorter run, for where the worm is left then.
        dig = ai.torch(from, { facing = facing, aim = aim, run = cut })
        stopped = why
    end
    if dig.run < M.min_dug then return nil, dig.stop == "blocked" and "blocked" or "air" end
    -- A torch carried along open ground changes nothing: the dig must go through land the worm does not fit in.
    if dig.wall < M.min_wall or dig.wall < dig.run * M.wall_share then return nil, "open" end
    local ends = { x = math.floor(dig.x), y = math.floor(dig.y) }
    if dig.fall < 0 or dig.fall > M.safe_fall then return nil, "drop" end
    if dig.fall > M.settle then
        ends.y = ends.y + dig.fall
        if not safe_landing(ends.x, ends.y) then return nil, "drop" end
    end
    -- Out the far side: the torch ran out of floor with open air in front.
    local out = not stopped and dig.stop == "no_floor" and not nav.solid(ends.x + facing * M.open_near, math.floor(dig.y)) and not nav.solid(ends.x + facing * M.open_far, math.floor(dig.y))
    return { facing = facing, rise = rise, aim = aim, run = dig.run, wall = dig.wall, cut = dig.cut, frames = dig.frames, stop = stopped or dig.stop, fall = dig.fall, ends = ends, out = out }
end

-- The heading from a spot toward the goal and the dig it gives; nil and the reason when the torch is no use from there.
local function dig_from(from, goal, min_across, allies)
    local drums = scoring.explosives()
    local dx, dy = goal.x - from.x, goal.y - from.y
    if math.abs(dx) < min_across then return nil, "across" end
    local ok, steep = in_reach(from, goal, min_across)
    if not ok then return nil, steep end
    -- A worm standing on another worm or a drum steps off it as the torch moves it, falls and the torch goes out.
    if nav.obstacle_near({ x = from.x, y = from.y + M.feet }, nil, M.perch) then return nil, "perch" end
    local facing = dx < 0 and -1 or 1
    local rise = math.max(-M.max_rise, math.min(M.max_rise, -dy / math.abs(dx)))
    local best, why
    -- The straight heading and flatter ones: the one whose end is nearest the goal.
    for _, r in ipairs({ rise, rise / 2, 0 }) do
        local dig, stopped = model_dig(from, facing, r, math.abs(dx), drums, allies)
        if dig then
            dig.left = scoring.distance(dig.ends, goal)
            -- A dig that comes out the far side opens the way on, which ranks as some distance.
            dig.rank = dig.left - (dig.out and M.out_bonus or 0)
            -- A dig that ends short must leave the goal where the torch can still get to it.
            if dig.left > M.arrive and not dig.out and not in_reach(dig.ends, goal, 0) then dig, stopped = nil, "astray" end
        end
        if dig and (not best or dig.rank < best.rank) then best = dig end
        why = why or stopped
        if r == 0 then break end
    end
    if best then return best end
    return nil, why
end

-- The tunnel a worm is in the middle of and the enemy it is for: kept while the worm stands where its last dig ended, the enemy lives and has not moved, and no other enemy is much nearer.
local function unfinished(worm, enemies)
    local kept = M.plans[worm.id]
    if not kept then return nil end
    local enemy
    for _, other in ipairs(enemies) do
        if other.id == kept.enemy then enemy = other end
    end
    local keep = enemy and scoring.distance(kept.ends, worm) <= M.momentum_near and scoring.distance(enemy, kept.at) <= M.goal_moved
    for _, other in ipairs(enemies) do
        if keep and scoring.distance(other, worm) < scoring.distance(enemy, worm) * M.nearer_share then keep = false end
    end
    if not keep then
        M.plans[worm.id] = nil
        return nil
    end
    return kept, enemy
end

-- The team mates that sit at the end of a tunnel of their own, still being dug.
local function diggers(worm)
    local list = {}
    for _, mate in ipairs(worms.allies(worm)) do
        local kept = M.plans[mate.id]
        if kept and mate.hp > 0 and scoring.distance(kept.ends, mate) <= M.momentum_near then list[#list + 1] = mate end
    end
    return list
end

function M.evaluator(turn)
    local E = { plan = nil, note = "" }

    -- The first call finds the goal and the spots to dig from; the next ones rate a few spots each.
    function E:evaluate()
        if self.starts then return self:rate() end
        local worm = turn.worm
        local enemy, away
        -- A worm in the middle of a tunnel keeps the enemy it set out for.
        local kept, wanted = unfinished(worm, turn.enemies)
        if kept then enemy, away = wanted, scoring.distance(wanted, worm) end
        for _, other in ipairs(kept and {} or turn.enemies) do
            local d = scoring.distance(other, worm)
            if not away or d < away then enemy, away = other, d end
        end
        if not enemy then
            self.note = "no enemy"
            return 0
        end
        -- The goal: of the floor round that enemy, the spot nearest to this worm.
        -- The enemy is itself an obstacle in the nav data, so the search starts from standing room on either side of it.
        local goal, near
        for _, side in ipairs(M.beside) do
            local start = nav.stand({ x = math.floor(enemy.x) + side, y = math.floor(enemy.y) - M.beside_up })
            if start and math.abs(start.y - enemy.y) <= M.beside_drop then
                local spots = nav.reach(start, { seconds = M.around_seconds }).ground:spots(8)
                spots[#spots + 1] = start
                for _, s in ipairs(spots) do
                    local d = scoring.distance(s, worm)
                    if not near or d < near then goal, near = s, d end
                end
            end
        end
        -- No floor round it (an enemy at the bottom of a drilled shaft), or floor on this worm's side of a wall: then the dig goes at the enemy itself.
        if not goal or near < M.min_distance then
            if away < M.direct_min or nav.sees(worm, enemy) then
                self.quiet = true
                self.note = string.format("already %d px from worm %d with nothing between", math.floor(away), enemy.id)
                return 0
            end
            goal, near, self.direct = { x = math.floor(enemy.x), y = math.floor(enemy.y) }, away, true
        end
        -- Where to dig from: the ground this worm can walk to, nearest to the goal first.
        local reach = nav.reach(worm, { seconds = ai.turn_status():time_remaining() * M.walk_share })
        local starts = reach.ground:spots(8)
        local here = nav.stand(worm)
        if here then starts[#starts + 1] = here end
        table.sort(starts, function(a, b) return scoring.distance(a, goal) < scoring.distance(b, goal) end)
        -- Ground the worm can walk to needs no tunnel.
        if starts[1] and scoring.distance(starts[1], goal) < M.walkable then
            self.quiet = true
            self.note = string.format("the floor round worm %d can be walked to", enemy.id)
            M.plans[worm.id] = nil
            return 0
        end
        -- Only spots the torch can get to the goal from are worth a dig; the others are counted by reason.
        self.why = {}
        local across = self.direct and M.direct_min or M.min_across
        local able = {}
        local digging = diggers(worm)
        for _, s in ipairs(starts) do
            local ok, why = in_reach(s, goal, across)
            -- A team mate's tunnel is left to the mate.
            for _, mate in ipairs(digging) do
                if scoring.distance(mate, s) < M.taken_near then ok, why = nil, "taken" end
            end
            if ok then able[#able + 1] = s else self.why[why] = (self.why[why] or 0) + 1 end
        end
        self.tried = #starts
        starts = able
        -- The end of the tunnel the worm stands in is tried first, from where it sits: lower than any standing position.
        if kept then table.insert(starts, 1, { x = math.floor(worm.x), y = math.floor(worm.y), here = true }) end
        self.kept = kept
        self.reach, self.goal, self.enemy, self.near = reach, goal, enemy, near
        self.allies = allies_minded(turn)
        self.starts, self.next, self.left = starts, 1, nil
        self.info = { goal = goal, enemy = enemy, near = near, starts = starts }
        return nil
    end

    -- Rates the next few spots: the dig whose end comes nearest to the goal wins.
    function E:rate()
        local worm, goal = turn.worm, self.goal
        local last = math.min(#self.starts, M.starts)
        for i = self.next, math.min(last, self.next + M.per_frame - 1) do
            local from = self.starts[i]
            local dig, why = dig_from(from, goal, self.direct and M.direct_min or M.min_across, self.allies)
            if dig then
                -- The gain is the real distance closed; carrying on a tunnel needs less of it than starting one.
                if dig.left > self.near - (from.here and M.carry_gain or M.min_gain) then
                    why = "no_gain"
                -- The dig from the end of the worm's own tunnel wins over any other.
                elseif from.here or (not (self.plan and self.plan.from.here) and (not self.rank or dig.rank < self.rank)) then
                    self.left, self.rank = dig.left, dig.rank
                    self.plan = { min_across = self.direct and M.direct_min or M.min_across, reach = self.reach, from = from, goal = goal, enemy = self.enemy, dig = dig, stay = from.here or scoring.distance(from, worm) < 4 }
                end
            end
            if from.here then self.here_why = why end
            if why then self.why[why] = (self.why[why] or 0) + 1 end
        end
        self.next = self.next + M.per_frame
        if self.next <= last then return nil end
        local plan = self.plan
        local keep = plan and plan.from.here
        -- The tunnel the worm stood in gives no dig on: it is over, whatever else is planned.
        if self.kept and not keep then M.plans[worm.id] = nil end
        if not plan then
            -- The commonest reason among the spots tried says what kind of place this is.
            local most
            local names = { "air", "open", "across", "above", "below", "astray", "drop", "blocked", "drum", "perch", "ally", "taken", "no_gain", "no_model" }
            for _, name in ipairs(names) do
                if self.why[name] and (not most or self.why[name] > self.why[most]) then most = name end
            end
            self.info.why = self.why
            local counts = {}
            for _, name in ipairs(names) do
                if self.why[name] then counts[#counts + 1] = name .. " " .. self.why[name] end
            end
            self.note = string.format("no dig toward %d,%d by worm %d from %d spots, mostly: %s (%s)", goal.x, goal.y, self.enemy.id, self.tried, M.reasons[most] or "nothing tried", table.concat(counts, ", "))
            -- A worm shut in part way through a tunnel is kept with its land for study; one at the tunnel's open mouth is not stalled.
            local shut = self.here_why == "blocked" or self.here_why == "no_model" or self.here_why == "no_gain" or self.here_why == "astray"
            if self.kept and shut and ai.repro then ai.repro("tunnel_stalled", { worm = worm, goal = goal, enemy = self.enemy, last = self.kept, here = self.here_why, why = self.why }) end
            return 0
        end
        self.info.from, self.info.dig, self.info.left = plan.from, plan.dig, self.left
        self.note = string.format("%s %d,%d, then dig %s for %d px%s (aim %.2f) toward %d,%d by worm %d, %d px left of %d", plan.stay and "from" or "walk to", plan.from.x,
            plan.from.y, plan.dig.facing < 0 and "left" or "right", math.floor(plan.dig.run), plan.dig.out and " and out the far side" or "", plan.dig.aim, goal.x, goal.y, self.enemy.id, math.floor(self.left), math.floor(self.near)) .. string.format(", %d px of it through land", math.floor(plan.dig.wall))
        -- A dig is worth the share of the way to the goal it closes: a few pixels toward a far enemy leave room for other actions.
        local gain = math.min(1, (self.near - self.left) / M.full_gain)
        if keep then
            self.note = self.note .. ", carrying on the tunnel from last turn"
            return M.momentum
        end
        return M.least + (M.most - M.least) * gain
    end

    function E:build()
        local plan = self.plan
        local function failed(t, text)
            t.result = text
            return "finish"
        end
        return {
            initial = "go",
            states = {
                -- Walking to the spot the dig starts from.
                go = {
                    enter = function() if not plan.stay then plan.move = plan.reach.ground:move_to(plan.from, { within = 1 }) end end,
                    update = function(t)
                        if not plan.move or plan.move.status == "done" then return "ready" end
                        if not plan.move.running then return recover.failed(t, M.name, "walk to the digging spot " .. plan.move.status .. " (" .. tostring(plan.move.reason) .. ")", plan.move) end
                    end,
                },
                ready = pause.state(pause.before_action, "light"),
                -- The dig is worked out again from where the worm really stands.
                light = {
                    enter = function() plan.tries = 0 end,
                    update = function(t)
                        if not nav.ready() then return end
                        local at = { x = math.floor(t.worm.x), y = math.floor(t.worm.y) }
                        local dig = dig_from(at, plan.goal, plan.min_across, allies_minded(t))
                        if not dig then
                            -- The rest of the turn is planned again from here, without the torch.
                            t.gave_up = t.gave_up or {}
                            t.gave_up.tunnel = true
                            t.note = string.format("tunnel: no dig stays in the land from %d,%d, where the worm ended up", at.x, at.y)
                            wa.log(string.format("BRAIN turn %d: %s, planning again", t.number or 0, t.note))
                            return "await_ready"
                        end
                        -- A failure is kept with the land as it was before the torch changed it.
                        if ai.repro_mark then t.marked = ai.repro_mark() ~= false end
                        local ok, why = ai.use(t.worm, M.weapon, { aim = dig.aim, facing = dig.facing })
                        if ok then
                            plan.dig, plan.at = dig, at
                            self.info.lit_at, self.info.lit_dig = at, dig
                            return "dig"
                        end
                        plan.tries = plan.tries + 1
                        if why ~= "busy" or plan.tries >= 25 then return failed(t, M.weapon .. " refused (" .. tostring(why) .. ")") end
                    end,
                },
                -- Digging: the torch is put out at the end of the planned run; it also goes out by itself.
                dig = {
                    enter = function() plan.frames = 0 end,
                    update = function(t)
                        plan.frames = plan.frames + 1
                        local digging = ai.is_digging(t.worm)
                        local run = (t.worm.x - plan.at.x) * plan.dig.facing
                        if digging and (run >= plan.dig.run or plan.frames >= ai.dig_frames(M.weapon) + M.max_frames) then ai.stop_digging(t.worm) end
                        if plan.frames < 5 or digging then return end
                        t.ok = scoring.distance(plan.at, t.worm) >= M.min_dug
                        -- The tunnel is kept for the worm's next turns: the enemy it is for and where the worm now sits.
                        M.plans[t.worm.id] = t.ok and { enemy = plan.enemy.id, at = { x = math.floor(plan.enemy.x), y = math.floor(plan.enemy.y) }, goal = plan.goal,
                            ends = { x = math.floor(t.worm.x), y = math.floor(t.worm.y) } } or nil
                        self.info.frames = plan.frames
                        local off = scoring.distance(plan.dig.ends, t.worm)
                        self.info.off = off
                        t.result = string.format("dug from %d,%d to %d,%d in %d frames (planned %d px to %d,%d, %d px off, %d px through land), toward %d,%d by worm %d", plan.at.x, plan.at.y, math.floor(t.worm.x),
                            math.floor(t.worm.y), plan.frames, math.floor(plan.dig.run), plan.dig.ends.x, plan.dig.ends.y, math.floor(off), math.floor(plan.dig.wall), plan.goal.x, plan.goal.y, plan.enemy.id)
                        return "finish"
                    end,
                },
            },
        }
    end

    return E
end

return M
