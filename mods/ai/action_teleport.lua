-- Action "teleport": with no shot and no way through the land, teleport to the best place on the map.
-- An action is a module with usable(turn) and evaluator(turn).
-- An evaluator has evaluate(), which returns a score from 0 to 1 and keeps the best plan it found in `plan`, and build(), which makes the execute states from that plan.
-- Places are standing spots found on a grid over the whole map, rated for cover from the enemies, height, firm ground and a crate to land on.

local scoring = require("scoring")
local pause = require("pause")
local crates = require("action_crates")

local M = { name = "teleport" }

M.grid = 16            -- Pixels between the points of the map the ground is looked for under.
M.looks_per_frame = 250
M.rates_per_frame = 30
M.apart = 16           -- Spots on one platform nearer than this count as one.
M.min_move = 80        -- A place nearer than this is no reason to spend a teleport.
M.min_gain = 0.05      -- The place must be this much better than where the worm stands.
M.firm_under = 14      -- Land must reach this far under the feet,
M.firm_beside = 8      -- also this far to either side, for the ground to count as firm.
M.feet = 9             -- Pixels from a standing position down to the floor.
M.grab_x = 28          -- A crate this near the spot on each axis is collected on arrival (the game's range is 32).
M.grab_y = 24
M.clear_x = 18         -- The game refuses a place where the worm would overlap a crate: 12 px beside one was refused, 16 taken.
M.clear_y = 20
M.beside = { 20, -20, 26, -26 } -- Columns beside a crate the ground is looked for at.
M.above = 28           -- With no ground beside a crate the worm is put this far above it and falls onto it.
M.above_reach = 16     -- The crate's own ground must be this near it for that.
M.retries = 4          -- Other places by a crate tried when the game refuses the first.
M.crate_values = { health = 0.95, weapon = 0.8, utility = 0.75 } -- What landing on a crate is worth by itself: more than any place without one.
M.place_top = 0.6      -- The most a place without a crate scores.
M.closed_share = 0.4   -- What a place with no way out on foot keeps of its score.
M.weights = { cover = 0.55, height = 0.3, firm = 0.15 }
M.test_crates = { "health", "weapon" } -- What the test puts on the map when it has no crates.
M.arrive_frames = 220  -- Frames a teleport is given to put the worm down.
M.arrived = 20         -- Pixels from the spot that count as there.

-- The test keeps crates on the map, at standing spots picked at random, so that landing on one is seen.
local function test_crates(turn)
    if #wa.crates.all() > 0 then return end
    local size = wa.world.size()
    for _, kind in ipairs(M.test_crates) do
        for _ = 1, 20 do
            local spot = nav.spot({ x = wa.random(20, size.w - 20), y = wa.random(20, size.h - 20) })
            if spot and not spot.wet and not spot.hazard then
                local ok = pcall(wa.crates.spawn, { x = spot.x, y = spot.y - 3, kind = kind, health = 25, drop = "none" })
                wa.log(string.format("TELEPORT turn %d: test %s crate put at %d,%d: %s", turn.number, kind, spot.x, spot.y - 3, tostring(ok)))
                break
            end
        end
    end
end

function M.usable(turn)
    if ai.arg("wkai") == "brain-teleport" then
        if turn.worm:ammo("teleport") == 0 then turn.worm:ammo("teleport", { set = 1 }) end
        test_crates(turn)
    end
    if turn.worm:ammo("teleport") == 0 then return false, "no teleport" end
    return true
end

local function firm(spot)
    local y = spot.y + M.feet + M.firm_under
    return nav.solid(spot.x, y) and nav.solid(spot.x - M.firm_beside, y) and nav.solid(spot.x + M.firm_beside, y)
end

-- The value of the crate a worm put down at the spot lands on, 0 with none.
local function crate_value(spot, list)
    local best = 0
    for _, crate in ipairs(list) do
        if math.abs(crate.x - spot.x) <= M.grab_x and math.abs(crate.y - spot.y) <= M.grab_y then best = math.max(best, M.crate_values[crate.kind]) end
    end
    return best
end

-- True when a worm at the spot would overlap a crate, which the game does not teleport into.
local function on_crate(spot, list)
    for _, crate in ipairs(list) do
        if math.abs(crate.x - spot.x) < M.clear_x and math.abs(crate.y - spot.y) < M.clear_y then return true end
    end
    return false
end

-- True when a worm fits in the air at a point.
local function air(x, y)
    for _, p in ipairs({ { 0, 0 }, { -6, -9 }, { 6, -9 }, { -6, 9 }, { 6, 9 }, { 0, -9 }, { 0, 9 } }) do
        if nav.solid(x + p[1], y + p[2]) then return false end
    end
    return true
end

-- A place's score from 0 to 1 and what it is made of.
-- The place itself (cover, height, firm ground) counts up to place_top; a crate to land on sets the score to the crate's value, and the place only decides between crates.
function M.rate(spot, enemies, crate_list, height)
    local parts = { cover = scoring.spot(spot, enemies), height = scoring.clamp(1 - spot.y / height), firm = firm(spot) and 1 or 0, crate = crate_value(spot, crate_list) }
    local place = M.weights.cover * parts.cover + M.weights.height * parts.height + M.weights.firm * parts.firm
    if spot.closed then place = place * M.closed_share end
    if parts.crate > 0 then return parts.crate + (1 - parts.crate) * place, parts end
    return M.place_top * place, parts
end

function M.evaluator(turn)
    local E = { plan = nil, note = "", spots = {}, seen = {}, by_crate = {}, look = 0, rated = 0 }

    function E:evaluate()
        local worm = turn.worm
        if not self.size then
            self.size = wa.world.size()
            self.columns, self.rows = math.floor(self.size.w / M.grid), math.floor(self.size.h / M.grid)
            self.crates = {}
            for _, crate in ipairs(wa.crates.all()) do self.crates[#self.crates + 1] = { x = crate.x, y = crate.y, kind = crates.kind(crate) } end
            self.here = M.rate({ x = math.floor(worm.x), y = math.floor(worm.y) }, turn.enemies, {}, self.size.h)
            -- The ground beside each crate is a place of its own, whatever the grid finds.
            for _, crate in ipairs(self.crates) do
                local x, y = math.floor(crate.x), math.floor(crate.y)
                for _, dx in ipairs(M.beside) do
                    local spot = nav.spot({ x = x + dx, y = y })
                    if spot and not spot.wet and not spot.hazard then self.spots[#self.spots + 1] = spot end
                end
                -- The air above the crate, rated as the ground the crate rests on.
                local ground, top = nav.spot({ x = x, y = y }), y - M.above
                if ground and not ground.wet and not ground.hazard and math.abs(ground.x - x) <= M.above_reach and math.abs(ground.y - y) <= M.above_reach and air(x, top) then
                    self.spots[#self.spots + 1] = { x = ground.x, y = ground.y, closed = ground.closed, target = { x = x, y = top } }
                end
            end
        end
        -- First the ground under every point of the grid, a part a frame.
        local total = self.columns * self.rows
        if self.look < total then
            for _ = 1, M.looks_per_frame do
                if self.look >= total then break end
                local x, y = (self.look % self.columns) * M.grid + M.grid / 2, math.floor(self.look / self.columns) * M.grid + M.grid / 2
                self.look = self.look + 1
                local spot = nav.spot({ x = x, y = y })
                if spot and not spot.wet and not spot.hazard then
                    local id = spot.platform .. ":" .. math.floor(spot.x / M.apart)
                    if not self.seen[id] then
                        self.seen[id] = true
                        self.spots[#self.spots + 1] = spot
                    end
                end
            end
            return nil
        end
        -- Then the places are rated, a part a frame.
        for _ = 1, M.rates_per_frame do
            self.rated = self.rated + 1
            local spot = self.spots[self.rated]
            if not spot then break end
            if scoring.distance(spot, worm) >= M.min_move and (spot.target or not on_crate(spot, self.crates)) then
                local score, parts = M.rate(spot, turn.enemies, self.crates, self.size.h)
                if parts.crate > 0 then self.by_crate[#self.by_crate + 1] = { spot = spot, score = score } end
                if not self.plan or score > self.plan.score then self.plan = { spot = spot, score = score, parts = parts } end
            end
        end
        if self.rated < #self.spots then return nil end
        self.info = { places = #self.spots, here = self.here, best = self.plan }
        if not self.plan or self.plan.score - self.here < M.min_gain then
            self.note = string.format("no place among %d is better than here by %.2f (here %.2f, best %.2f; %d crates, %d places by one)", #self.spots, M.min_gain, self.here,
                self.plan and self.plan.score or 0, #self.crates, #self.by_crate)
            for _, crate in ipairs(self.crates) do
                local ground = nav.spot({ x = math.floor(crate.x) + M.beside[1], y = math.floor(crate.y) })
                self.note = self.note .. string.format("; %s crate %d,%d, solid there %s, %d px away, ground beside %s", crate.kind, math.floor(crate.x), math.floor(crate.y), tostring(nav.solid(math.floor(crate.x), math.floor(crate.y))), math.floor(scoring.distance(crate, worm)),
                    ground and string.format("%d,%d%s%s", ground.x, ground.y, ground.wet and " wet" or "", ground.hazard and " hazard" or "") or "none")
            end
            self.plan, self.quiet = nil, true
            return 0
        end
        local p = self.plan.parts
        self.note = string.format("to %d,%d, best of %d places: score %.2f against %.2f here (cover %.2f, height %.2f, firm %d, crate %.1f%s)", self.plan.spot.x, self.plan.spot.y, #self.spots,
            self.plan.score, self.here, p.cover, p.height, p.firm, p.crate, (self.plan.spot.closed and ", no way out on foot" or "") .. (self.plan.spot.target and ", dropping in from above the crate" or ""))
        return self.plan.score
    end

    function E:build()
        local plan, by_crate = self.plan, self.by_crate
        table.sort(by_crate, function(a, b) return a.score > b.score end)
        -- The crates in reach of the spot that are still on the map.
        local function crates_left()
            local count = 0
            for _, crate in ipairs(wa.crates.all()) do
                if math.abs(crate.x - plan.spot.x) <= M.grab_x and math.abs(crate.y - plan.spot.y) <= M.grab_y then count = count + 1 end
            end
            return count
        end
        return {
            initial = "ready",
            states = {
                ready = pause.state(pause.before_action, "go"),
                go = {
                    enter = function(t)
                        plan.from = { x = math.floor(t.worm.x), y = math.floor(t.worm.y) }
                        plan.sent, plan.why = ai.teleport(t.worm, plan.spot.target or plan.spot)
                        -- A place by a crate the game refuses gives way to the next best ones by a crate.
                        if not plan.sent and plan.parts.crate > 0 then
                            local tried = 0
                            for _, other in ipairs(by_crate) do
                                if tried >= M.retries then break end
                                if other.spot ~= plan.spot then
                                    tried = tried + 1
                                    plan.sent, plan.why = ai.teleport(t.worm, other.spot.target or other.spot)
                                    if plan.sent then plan.spot = other.spot break end
                                end
                            end
                        end
                        plan.waited = 0
                    end,
                    update = function(t)
                        if not plan.sent then
                            t.ok = false
                            t.result = string.format("teleport to %d,%d refused: %s", plan.spot.x, plan.spot.y, tostring(plan.why))
                            return "finish"
                        end
                        plan.waited = plan.waited + 1
                        local off = scoring.distance(plan.spot.target or plan.spot, t.worm)
                        local there = off <= M.arrived and t.worm.state ~= "teleporting"
                        if not there and plan.waited < M.arrive_frames then return end
                        t.ok = there
                        t.ended = true
                        t.result = string.format("teleported from %d,%d to %d,%d, standing %d px from the spot after %d frames", plan.from.x, plan.from.y, plan.spot.x, plan.spot.y, math.floor(off),
                            plan.waited)
                        if plan.parts.crate > 0 then t.result = t.result .. (crates_left() == 0 and ", crate collected" or ", crate not collected") end
                        return "finish"
                    end,
                },
            },
        }
    end

    return E
end

return M
