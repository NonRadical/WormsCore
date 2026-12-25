-- Action "tunnel": the last resort for a worm that cannot get at anyone: walk as near as the ground allows to the floor round the nearest enemy, then dig the rest of the way with the blow torch.
-- The dig is planned along the torch's line and kept inside the land: it ends a padding short of where the line would come out over a drop, so a worm does not dig itself into a fall or the water.
-- An action is a module with usable(turn) and evaluator(turn).
-- An evaluator has evaluate(), which returns a score from 0 to 1 and keeps the best plan it found in `plan`, and build(), which makes the execute states from that plan.
-- Measured with torchtest.lua: the torch moves the worm about 0.52 px a frame for 250 frames at most (some 130 px), along the aim within about 20 degrees of level,
-- the turn clock stands still meanwhile, it goes out by itself in open air and fire pressed again puts it out; the retreat time follows.

local pause = require("pause")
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
M.reach = 125        -- Pixels across one torch digs at most.
M.step = 3           -- Pixels between the points of the line that are looked at.
M.padding = 12       -- Pixels of land kept between the end of the dig and open air over a drop.
M.floor_within = 8   -- Open air on the line is walked through when there is floor this near under the worm.
M.bite = 9           -- A torch held level or upward must meet land within this many pixels: one lit 14 px from the land went out at once.
M.drum_clear = 30    -- Pixels the line of the dig keeps from an oil drum.
M.walkable = 12      -- Pixels: a reachable spot this near the goal means the goal can be walked to.
M.breakout = 8       -- Pixels past the far side of the land a dig goes on, so the worm comes out.
M.out_bonus = 40     -- Pixels a dig that comes out the far side counts as nearer the goal.
M.sunk_within = 16   -- Pixels above the line the floor may be for a worm sunk into it after a dig.
M.under = 10         -- Land must reach this far under the line, or the tunnel's floor is too thin.
M.feet = 10          -- Pixels under a worm's position where what it stands on is looked at.
M.perch = 5          -- An obstacle this near that point is what the worm stands on.
M.ally_clear = 22    -- Pixels the line of the dig keeps from a team mate: the torch burns whoever it reaches.
M.ally_behind = 6    -- A team mate further than this behind the worm is out of the torch's way.
M.safe_fall = 100    -- Pixels the worm may fall out of a dig: under the highest drop that costs health.
M.fall_step = 30     -- Pixels between the looks for ground under the end of a dig.
M.fall_across = 10   -- Ground further than this to the side is not under the worm.
M.min_dug = 10       -- Pixels moved under which the dig counts as failed.
M.min_distance = 50  -- Pixels: with the floor round the enemy nearer than this, the dig goes at the enemy itself.
M.direct_min = 14    -- Pixels across from the enemy under which there is nothing left to dig.
M.max_rise = 0.36    -- The steepest the torch is aimed, as rise over run (20 degrees).
M.max_frames = 300   -- The dig is given up after this long.

function M.usable(turn)
    if (turn.free_torch or ai.arg("wkai") == "allytest") and turn.worm:ammo(M.weapon) == 0 then turn.worm:ammo(M.weapon, { set = 1 }) end
    if turn.worm:ammo(M.weapon) == 0 then return false, "no blow torch" end
    if turn.gave_up and turn.gave_up.tunnel then return false, "had no dig from the spot it went to" end
    return true
end

-- The team mates a worm keeps its digging away from: none for one that does not mind friendly fire.
local function allies_minded(turn)
    local traits = turn.profile and turn.profile.traits
    if traits and traits.friendly_fire == 0 then return {} end
    return worms.allies(turn.worm)
end

-- The floor right under a point of the line, when there is one.
local function floor_under(x, y)
    local stand = nav.stand({ x = x, y = y })
    -- A worm that has just dug sits lower than its standing position, so the floor may be found well above the line.
    return stand and stand.y - y <= M.floor_within and stand.y - y >= -M.sunk_within
end

-- How far across the torch may dig from `from` on this heading before the line leaves the land over a drop; 0 when it cannot start.
-- `rise` is the line's rise over run, up positive.
-- Whether a worm coming out of the land at a point lands close under it, on ground away from water and hazards.
local function safe_exit(x, y)
    -- The first ground under the point, looked for a stretch at a time down to the highest fall that costs no health.
    for down = 0, M.safe_fall, M.fall_step do
        local spot = nav.spot({ x = x, y = y + down })
        if spot and math.abs(spot.x - x) <= M.fall_across and spot.y >= y - M.sunk_within then
            return spot.y - y <= M.safe_fall and not spot.wet and not spot.hazard
        end
    end
    return false
end

-- Why a line gives no dig, as the notes and repro records name it.
M.reasons = {
    across = "the goal is above or below, not across",
    perch = "the spot rests on a worm or drum, not on land",
    ally = "a team mate is in the torch's way",
    air = "no land in front of the torch",
    drop = "the line comes out over a drop",
    thin = "too little land under the line",
    drum = "an oil drum is in the way",
    no_gain = "the dig would end no nearer",
}

-- How far across the torch may dig from `from` on this heading before the line leaves the land over a drop, whether it digs any land, and what stopped it.
-- `rise` is the line's rise over run, up positive.
local function safe_run(from, facing, rise, want, drums, allies)
    local far = math.min(M.reach, want)
    local dug = false
    -- A team mate on the line rules the whole heading out, not just the part past it: the worm would have to burn through it.
    for run = 0, far, M.step do
        local at = { x = from.x + facing * run, y = from.y - rise * run }
        for _, ally in ipairs(allies) do
            if (ally.x - from.x) * facing > -M.ally_behind and scoring.distance(ally, at) < M.ally_clear then return 0, false, "ally" end
        end
    end
    for run = M.step, far, M.step do
        local x, y = math.floor(from.x + facing * run), math.floor(from.y - rise * run)
        -- The dig keeps clear of oil drums, which the torch would set off.
        for _, drum in ipairs(drums) do
            if scoring.distance(drum, { x = x, y = y }) < M.drum_clear then return math.max(0, run - M.step), dug, "drum" end
        end
        if nav.solid(x, y) then
            -- Inside the land: the tunnel needs land under it too.
            -- A thin floor the worm may fall through is dug on over when the fall is a safe one.
            if not nav.solid(x, y + M.under) and not safe_exit(x, y) then return math.max(0, run - M.padding), dug, "thin" end
            dug = true
        elseif dug and not floor_under(x, y) then
            -- Out of the far side of the land: dug through when the worm comes down safely there, else stopped short of it.
            if safe_exit(x + facing * M.breakout, y) then return run + M.breakout, dug, "out", true end
            return math.max(0, run - M.padding), dug, "drop"
        elseif rise >= 0 then
            -- A torch held level or upward goes out in open air, so the land must begin right in front of the worm.
            if dug or run > M.bite then return dug and math.max(0, run - M.padding) or 0, dug, dug and "drop" or "air" end
        elseif not floor_under(x, y) then
            -- Open air with nothing to stand on before any land is met.
            return 0, dug, "air"
        end
    end
    return far, dug, "air"
end

-- The heading from a spot toward the goal and how far it can be dug; nil and the reason when the torch is no use from there.
local function dig_from(from, goal, min_across, allies)
    local drums = wa.oil.all()
    local dx, dy = goal.x - from.x, goal.y - from.y
    if math.abs(dx) < min_across then return nil, "across" end
    -- A worm standing on another worm or a drum steps off it as the torch moves it, falls and the torch goes out.
    if nav.obstacle_near({ x = from.x, y = from.y + M.feet }, nil, M.perch) then return nil, "perch" end
    local facing = dx < 0 and -1 or 1
    local rise = math.max(-M.max_rise, math.min(M.max_rise, -dy / math.abs(dx)))
    local why
    -- The straight heading first, then flatter ones, which come out of the land less often.
    for _, r in ipairs({ rise, rise / 2, 0 }) do
        local run, dug, stopped, out = safe_run(from, facing, r, math.abs(dx), drums, allies)
        if dug and run >= M.min_dug then
            -- The angle from its tangent, by the series for small angles, as the torch only takes shallow ones.
            return { facing = facing, rise = r, run = run, out = out or false, aim = 0.5 + r * (1 - r * r / 3) * 57.3 / 180 }
        end
        why = why or stopped
    end
    return nil, why
end

function M.evaluator(turn)
    local E = { plan = nil, note = "" }

    -- The first call finds the goal and the spots to dig from; the next ones rate a few spots each.
    function E:evaluate()
        if self.starts then return self:rate() end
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
            return 0
        end
        self.reach, self.goal, self.enemy, self.near = reach, goal, enemy, near
        self.allies = allies_minded(turn)
        self.starts, self.next, self.left, self.why = starts, 1, nil, {}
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
                -- A dig that comes out the far side opens the way on, which counts as much as some distance.
                local left = scoring.distance({ x = from.x + dig.facing * dig.run, y = from.y - dig.rise * dig.run }, goal) - (dig.out and M.out_bonus or 0)
                if left > self.near - M.min_gain then
                    why = "no_gain"
                elseif not self.left or left < self.left then
                    self.left = left
                    self.plan = { min_across = self.direct and M.direct_min or M.min_across, reach = self.reach, from = from, goal = goal, enemy = self.enemy, dig = dig, stay = scoring.distance(from, worm) < 4 }
                end
            end
            if why then self.why[why] = (self.why[why] or 0) + 1 end
        end
        self.next = self.next + M.per_frame
        if self.next <= last then return nil end
        local plan = self.plan
        if not plan then
            -- The commonest reason among the spots tried says what kind of place this is.
            local most
            for _, name in ipairs({ "air", "across", "drop", "thin", "drum", "perch", "ally", "no_gain" }) do
                if self.why[name] and (not most or self.why[name] > self.why[most]) then most = name end
            end
            self.info.why = self.why
            self.note = string.format("no dig toward %d,%d by worm %d from %d spots, mostly: %s", goal.x, goal.y, self.enemy.id, last, M.reasons[most] or "nothing tried")
            return 0
        end
        self.info.from, self.info.dig, self.info.left = plan.from, plan.dig, self.left
        self.note = string.format("%s %d,%d, then dig %s for %d px%s (aim %.2f) toward %d,%d by worm %d, %d px left of %d", plan.stay and "from" or "walk to", plan.from.x,
            plan.from.y, plan.dig.facing < 0 and "left" or "right", math.floor(plan.dig.run), plan.dig.out and " and out the far side" or "", plan.dig.aim, goal.x, goal.y, self.enemy.id, math.floor(self.left), math.floor(self.near))
        return 0.5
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
                        if not plan.move.running then return failed(t, "walk to the digging spot " .. plan.move.status .. " (" .. tostring(plan.move.reason) .. ")") end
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
                        if digging and (run >= plan.dig.run or plan.frames >= M.max_frames) then ai.stop_digging(t.worm) end
                        if plan.frames < 5 or digging then return end
                        t.ok = scoring.distance(plan.at, t.worm) >= M.min_dug
                        self.info.frames = plan.frames
                        t.result = string.format("dug from %d,%d to %d,%d in %d frames (planned %d px), toward %d,%d by worm %d", plan.at.x, plan.at.y, math.floor(t.worm.x),
                            math.floor(t.worm.y), plan.frames, math.floor(plan.dig.run), plan.goal.x, plan.goal.y, plan.enemy.id)
                        return "finish"
                    end,
                },
            },
        }
    end

    return E
end

return M
