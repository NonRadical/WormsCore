-- Action "crates": walk to a crate the worm can get to, then plan the rest of the turn again.
-- An action is a module with usable(turn) and evaluator(turn).
-- An evaluator has evaluate(), which returns a score from 0 to 1 and keeps the best plan it found in `plan`, and build(), which makes the execute states from that plan.
-- The game collects a crate for a walking worm once their boxes are near enough, so the walk goes to the standing spot nearest the crate, on the crate's own ground when there is any.

local scoring = require("scoring")

local M = { name = "crates" }

M.time_share = 0.6   -- Part of the turn time left that the walk may take, so there is time to act after it.
M.grab_x = 22        -- A spot this near the crate across and
M.grab_y = 24        -- this near up or down collects it: the game takes a crate within 32 px on each axis, seen at 28 and 29.
M.moving = 0.05      -- A crate faster than this, in pixels a frame, is still coming down.
M.gone = 10          -- No crate within this of where it was means it was collected.
M.tries = 2          -- Walks at one crate before it is given up for the turn.
M.values = { health = 1.0, weapon = 0.8, utility = 0.7 }
M.time_cost = 0.5    -- Share of a crate's value a walk taking all the allowed time loses.
M.test_crates = 2    -- Crates the test puts within the worm's reach each turn.
M.test_least = 50    -- Pixels from the worm a test crate is put at least.

-- A crate's kind, read from the entity: 1 weapon, 2 health, 4 utility at +0x124.
function M.kind(crate)
    local raw = ai.peek and ai.peek(crate.id, 0x124)
    return raw == 2 and "health" or raw == 4 and "utility" or "weapon"
end

local function key(crate)
    return math.floor(crate.x) .. "," .. math.floor(crate.y)
end

-- Whether a crate still lies where one was.
local function still_there(at)
    for _, crate in ipairs(wa.crates.all()) do
        if math.abs(crate.x - at.x) <= M.gone and math.abs(crate.y - at.y) <= M.gone then return true end
    end
    return false
end

-- The spot of a reach to walk to for a crate: the nearest one within grabbing distance, with the frames it takes; nil when none is.
function M.pickup(reach, crate)
    local at = { x = math.floor(crate.x), y = math.floor(crate.y) }
    -- The ground the crate lies on comes first: a spot on another level may be nearer and still not take it.
    local floor = nav.spot(at)
    local best, best_d
    for _, aim in ipairs({ floor or at, at }) do
        local spot = reach.ground:nearest(aim)
        if spot and math.abs(spot.x - at.x) <= M.grab_x and math.abs(spot.y - at.y) <= M.grab_y then
            local d = math.abs(spot.x - at.x) + math.abs(spot.y - at.y)
            if not best_d or d < best_d then best, best_d = spot, d end
        end
    end
    if not best then return nil end
    return best, reach.ground:frames_at(best) or 0
end

-- The test puts crates on ground the worm can get to, further off than a step, some of it up a jump or down a drop.
local function test_crates(turn)
    if turn.test_crates_put or ai.arg("wkai") ~= "brain-crates" then return end
    turn.test_crates_put = true
    local worm = turn.worm
    local spots = {}
    for _, spot in ipairs(nav.reach(worm, { seconds = ai.turn_status():time_remaining() * M.time_share }).ground:spots(6)) do
        if scoring.distance(spot, worm) >= M.test_least then spots[#spots + 1] = spot end
    end
    for n = 1, math.min(M.test_crates, #spots) do
        local spot = table.remove(spots, wa.random(1, #spots))
        local kinds = { "health", "weapon", "utility" }
        local kind = kinds[(turn.number + n) % 3 + 1]
        local ok = pcall(wa.crates.spawn, { x = spot.x, y = spot.y - 3, kind = kind, health = 25, drop = "none" })
        wa.log(string.format("CRATE turn %d: test %s crate put at %d,%d: %s", turn.number, kind, spot.x, spot.y - 3, tostring(ok)))
    end
    turn.test_wait = 12
end

function M.usable(turn)
    test_crates(turn)
    if #wa.crates.all() == 0 then return false, "no crates" end
    return true
end

function M.evaluator(turn)
    local E = { plan = nil, note = "", quiet = true }

    function E:evaluate()
        -- Crates the test has just put need a few frames to settle and for the nav data to follow.
        if turn.test_wait and turn.test_wait > 0 then
            turn.test_wait = turn.test_wait - 1
            return nil
        end
        local worm = turn.worm
        turn.crates_tried = turn.crates_tried or {}
        local seconds = ai.turn_status():time_remaining() * M.time_share
        local reach = nav.reach(worm, { seconds = seconds })
        local budget = math.max(1, seconds * 50)
        local best, counts = nil, { far = 0, falling = 0, tried = 0 }
        for _, crate in ipairs(wa.crates.all()) do
            local at = { x = math.floor(crate.x), y = math.floor(crate.y) }
            if (turn.crates_tried[key(crate)] or 0) >= M.tries then
                counts.tried = counts.tried + 1
            elseif math.abs(crate.vx) > M.moving or math.abs(crate.vy) > M.moving then
                counts.falling = counts.falling + 1
            else
                local spot, frames = M.pickup(reach, crate)
                if not spot then
                    counts.far = counts.far + 1
                else
                    local kind = M.kind(crate)
                    local score = M.values[kind] * (1 - M.time_cost * math.min(1, frames / budget))
                    if not best or score > best.score then best = { crate = at, key = key(crate), kind = kind, spot = spot, frames = frames, score = score } end
                end
            end
        end
        if not best then
            self.note = string.format("no crate to walk to (%d out of reach, %d still falling, %d given up)", counts.far, counts.falling, counts.tried)
            return 0
        end
        best.reach = reach
        self.plan = best
        self.note = string.format("%s crate at %d,%d: walk to %d,%d (%d frames)", best.kind, best.crate.x, best.crate.y, best.spot.x, best.spot.y, best.frames)
        return best.score
    end

    function E:build()
        local plan = self.plan
        return {
            initial = "go",
            states = {
                -- Walks to the crate, then the turn is planned again with the time that is left.
                go = {
                    enter = function(t)
                        t.crated = true
                        t.crates_tried[plan.key] = (t.crates_tried[plan.key] or 0) + 1
                        plan.from = { x = math.floor(t.worm.x), y = math.floor(t.worm.y) }
                        plan.move = plan.reach.ground:move_to(plan.spot, { within = 1 })
                    end,
                    update = function(t)
                        -- The crate is gone as soon as the worm touches it, which may be before the walk ends.
                        local taken = not still_there(plan.crate)
                        if plan.move.running and not taken then return end
                        if plan.move.running then plan.move:cancel() end
                        local at = { x = math.floor(t.worm.x), y = math.floor(t.worm.y) }
                        t.note = string.format("%s the %s crate at %d,%d (walked from %d,%d to %d,%d, move %s)", taken and "collected" or "did not get", plan.kind, plan.crate.x, plan.crate.y,
                            plan.from.x, plan.from.y, at.x, at.y, tostring(plan.move.status))
                        wa.log(string.format("CRATE %s: turn %d, worm %d %s, try %d, spot %d,%d, %d px across and %d px up or down from the crate%s", taken and "PASS" or "FAIL", t.number, t.worm.id,
                            t.note, t.crates_tried[plan.key], plan.spot.x, plan.spot.y, math.abs(at.x - plan.crate.x), math.abs(at.y - plan.crate.y),
                            plan.move.reason and ", " .. tostring(plan.move.reason) or ""))
                        if not taken then
                            ai.repro("crate_missed", { turn = t.number, worm = t.worm, from = plan.from, crate = plan.crate, kind = plan.kind, spot = plan.spot, move = plan.move.status,
                                reason = plan.move.reason })
                        end
                        return "await_ready"
                    end,
                },
            },
        }
    end

    return E
end

return M
