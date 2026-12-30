-- Action "drill": for a worm with an enemy below it and no way down: walk to a spot over the enemy's level and dig straight down with the pneumatic drill.
-- The shaft is planned down the worm's column in the land: it ends a padding short of where it would break through over a drop, unless the worm lands close under the hole.
-- Measured with drilltest.lua: the drill takes the worm straight down about 0.65 px a frame for 250 frames at most (the weapon's time in the match, ai.dig_frames), falls through open air and drills on where it lands,
-- the turn clock stands still meanwhile and fire pressed again stops it.

local pause = require("pause")
local recover = require("recover")
local scoring = require("scoring")
local worms = require("worms")

local M = { name = "drill" }

M.weapon = "pneumatic_drill"
M.min_below = 40    -- Pixels the enemy must be below the worm for a shaft to be worth it.
M.across_share = 1   -- The enemy may be this many times as far across as it is below: past that it is not below but beside.
M.full_gain = 100   -- Pixels nearer the enemy at which a shaft is worth the most.
M.least = 0.15      -- What a shaft that only just gains is worth,
M.most = 0.5        -- and one that gains the full distance.
M.walk_share = 0.5  -- Part of the turn time left the walk to the drilling spot may take.
M.starts = 40       -- The reachable spots nearest to the enemy's column that are tried.
M.per_frame = 4     -- Spots rated in one frame.
M.beside = 24       -- Pixels across from the enemy the shaft keeps, so the worm does not come down on it.
M.reach = 0.6       -- Pixels of land the drill gets through a frame it runs: 150 px in the usual 5 s.
M.feet = 7          -- Pixels from a worm's position down to the ground it stands on.
M.padding = 12      -- Pixels of land kept between the end of the shaft and open air over a drop.
M.safe_fall = 30    -- Pixels the worm may fall out of the bottom of the shaft.
M.ally_clear = 26   -- Pixels across the shaft keeps from a team mate: the drill hurts whoever stands by it.
M.ally_above = 20   -- A team mate this far above the top of the shaft, or below its end, is still by it.
M.drum_clear = 30   -- Pixels the shaft keeps from an oil drum.
M.min_gain = 15     -- Pixels nearer to the enemy the end of the shaft must be than the worm is now.
M.min_dug = 10      -- Pixels moved under which the dig counts as failed.
M.max_frames = 50   -- The dig is given up this long after the drill should have stopped.

-- Why a column gives no shaft, as the notes and repro records name it.
M.reasons = { ally = "a team mate by the shaft", drop = "the shaft comes out over a drop", drum = "an oil drum by the shaft", short = "too little land to drill", no_gain = "no shaft ends nearer",
    beside = "right over the enemy" }

function M.usable(turn)
    if (ai.arg("wkai") == "brain-dig" or ai.arg("wkai") == "allytest") and turn.worm:ammo(M.weapon) == 0 then turn.worm:ammo(M.weapon, { set = 1 }) end
    if turn.worm:ammo(M.weapon) == 0 then return false, "no pneumatic drill" end
    return true
end

local function solid_under(x, y)
    return nav.solid(x - 3, y) or nav.solid(x, y) or nav.solid(x + 3, y)
end

-- How far down a shaft from `from` may go, up to `want` pixels, and why it stops short if it does.
local function shaft(from, want)
    local x, top = from.x, from.y + M.feet
    local depth, dug, why = 0, 0, nil
    local most = M.reach * ai.dig_frames(M.weapon)
    while depth < want and dug < most do
        if solid_under(x, top + depth) then
            depth, dug = depth + 1, dug + 1
        elseif depth < 3 then
            depth = depth + 1
        else
            -- Open air under the shaft: the worm falls to whatever ground is close below, or the shaft must end above it.
            local at = from.y + depth
            local landing = nav.spot({ x = x, y = at + 4 })
            if not landing or landing.wet or landing.hazard or landing.y <= at or landing.y - at > M.safe_fall or math.abs(landing.x - x) > 6 then
                depth, why = depth - M.padding, "drop"
                break
            end
            depth = landing.y - from.y + 1
        end
    end
    depth = math.min(depth, want)
    if depth < M.min_dug then return nil, why or "short" end
    for down = 0, depth, 15 do
        if scoring.explosive_near({ x = x, y = from.y + down }, M.drum_clear + 10) then return nil, "drum" end
    end
    return depth
end

function M.evaluator(turn)
    local E = { plan = nil, note = "" }

    -- The first call finds the enemy and the spots to drill from; the next ones rate a few spots each.
    function E:evaluate()
        if self.starts then return self:rate() end
        local worm = turn.worm
        local enemy, away
        for _, other in ipairs(turn.enemies) do
            local d = scoring.distance(other, worm)
            local below = other.y - worm.y
            if below >= M.min_below and math.abs(other.x - worm.x) <= below * M.across_share and (not away or d < away) then enemy, away = other, d end
        end
        if not enemy then
            self.quiet = true
            self.note = "no enemy below"
            return 0
        end
        local reach = nav.reach(worm, { seconds = ai.turn_status():time_remaining() * M.walk_share })
        local starts = reach.ground:spots(8)
        local here = nav.stand(worm)
        if here then starts[#starts + 1] = here end
        table.sort(starts, function(a, b) return math.abs(a.x - enemy.x) < math.abs(b.x - enemy.x) end)
        self.reach, self.enemy, self.near = reach, enemy, away
        self.allies = worms.allies(turn.worm)
        self.starts, self.next, self.left, self.why = starts, 1, nil, {}
        self.info = { enemy = enemy, near = away, starts = starts }
        return nil
    end

    function E:rate()
        local worm, enemy = turn.worm, self.enemy
        local last = math.min(#self.starts, M.starts)
        for i = self.next, math.min(last, self.next + M.per_frame - 1) do
            local from = self.starts[i]
            local depth, why
            if math.abs(from.x - enemy.x) < M.beside then why = "beside"
            elseif enemy.y - from.y < M.min_below or math.abs(from.x - enemy.x) > (enemy.y - from.y) * M.across_share then why = "no_gain"
            else depth, why = shaft(from, math.floor(enemy.y - from.y)) end
            -- A shaft that starts by a team mate, or passes one on the way down, is no plan at all.
            for _, ally in ipairs(depth and self.allies or {}) do
                if depth and math.abs(ally.x - from.x) < M.ally_clear and ally.y > from.y - M.ally_above and ally.y < from.y + depth + M.ally_above then depth, why = nil, "ally" end
            end
            if depth then
                local left = scoring.distance({ x = from.x, y = from.y + depth }, enemy)
                if left > self.near - M.min_gain then
                    why = "no_gain"
                elseif not self.left or left < self.left then
                    self.left = left
                    self.plan = { reach = self.reach, from = from, enemy = enemy, depth = depth, stay = scoring.distance(from, worm) < 4 }
                end
            end
            if why then self.why[why] = (self.why[why] or 0) + 1 end
        end
        self.next = self.next + M.per_frame
        if self.next <= last then return nil end
        local plan = self.plan
        if not plan then
            local most
            for _, name in ipairs({ "drop", "short", "drum", "ally", "beside", "no_gain" }) do
                if self.why[name] and (not most or self.why[name] > self.why[most]) then most = name end
            end
            self.info.why = self.why
            self.note = string.format("no shaft toward worm %d from %d spots, mostly: %s", enemy.id, last, M.reasons[most] or "nothing tried")
            return 0
        end
        self.info.from, self.info.depth, self.info.left = plan.from, plan.depth, self.left
        self.note = string.format("%s %d,%d, then drill down %d px toward worm %d, %d px left of %d", plan.stay and "from" or "walk to", plan.from.x, plan.from.y, plan.depth, enemy.id,
            math.floor(self.left), math.floor(self.near))
        -- A shaft is worth the share of the way to the enemy it closes.
        return M.least + (M.most - M.least) * math.min(1, (self.near - self.left) / M.full_gain)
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
                -- Walking to the spot the shaft starts from.
                go = {
                    enter = function() if not plan.stay then plan.move = plan.reach.ground:move_to(plan.from, { within = 1 }) end end,
                    update = function(t)
                        if not plan.move or plan.move.status == "done" then return "ready" end
                        if not plan.move.running then return recover.failed(t, M.name, "walk to the drilling spot " .. plan.move.status .. " (" .. tostring(plan.move.reason) .. ")", plan.move) end
                    end,
                },
                ready = pause.state(pause.before_action, "start"),
                -- The shaft is worked out again from where the worm really stands.
                start = {
                    enter = function() plan.tries = 0 end,
                    update = function(t)
                        if not nav.ready() then return end
                        local at = { x = math.floor(t.worm.x), y = math.floor(t.worm.y) }
                        local depth = shaft(at, math.floor(plan.enemy.y - at.y))
                        if not depth then return failed(t, string.format("no shaft from %d,%d, where the worm ended up", at.x, at.y)) end
                        -- A failure is kept with the land as it was before the drill changed it.
                        if ai.repro_mark then t.marked = ai.repro_mark() ~= false end
                        local ok, why = ai.use(t.worm, M.weapon)
                        if ok then
                            plan.depth, plan.at = depth, at
                            self.info.lit_at, self.info.lit_depth = at, depth
                            return "dig"
                        end
                        plan.tries = plan.tries + 1
                        if why ~= "busy" or plan.tries >= 25 then return failed(t, M.weapon .. " refused (" .. tostring(why) .. ")") end
                    end,
                },
                -- Drilling: fire is pressed again at the planned depth; the drill also stops by itself.
                dig = {
                    enter = function() plan.frames = 0 end,
                    update = function(t)
                        plan.frames = plan.frames + 1
                        local drilling = t.worm.drilling
                        local down = t.worm.y - plan.at.y
                        if drilling and not plan.stopped and (down >= plan.depth or plan.frames >= ai.dig_frames(M.weapon) + M.max_frames) then
                            plan.stopped = ai.use(t.worm, M.weapon)
                        end
                        -- Kept up to date, since the turn may be over the moment the drill stops.
                        t.ok = down >= M.min_dug
                        t.result = string.format("drilled from %d,%d down to %d,%d in %d frames (planned %d px), toward worm %d", plan.at.x, plan.at.y, math.floor(t.worm.x),
                            math.floor(t.worm.y), plan.frames, plan.depth, plan.enemy.id)
                        if plan.frames < 5 or drilling then return end
                        self.info.frames = plan.frames
                        return "finish"
                    end,
                },
            },
        }
    end

    return E
end

return M
