-- Action "jetpack": fly to the best scoring spot the jet pack gets to.
-- An action is a module with usable(turn) and evaluator(turn).
-- An evaluator has evaluate(), which returns a score from 0 to 1 and keeps the best plan it found in `plan`, and build(), which makes the execute states from that plan.
-- evaluate() is called once a frame until it returns a number, so one that has more to do than fits a frame returns nil and goes on at the next call.

local profiles = require("profiles")
local recover = require("recover")
local scoring = require("scoring")

local M = { name = "jetpack" }

M.min_gain = 0.15 -- A flight is only worth it for a spot this much better than where the worm stands.
M.walk_share = 0.4  -- Part of the turn time left a walk to a place to take off from may take.
M.walk_tries = 6    -- Places on the ground tried as take-offs, one a frame.
M.walk_step = 12    -- Pixels between the places looked at.
M.walk_worth = 0.8  -- Share of a flight's gain it is worth when the worm must walk to its take-off first.

-- Whether the worm has what the action needs; false comes with the reason.
function M.usable(turn)
    if not turn.free_jetpack and turn.worm:ammo("jet_pack") == 0 then return false, "no jet pack" end
    return true
end

function M.evaluator(turn)
    local E = { plan = nil, note = "" }

    -- With no flight from where the worm stands (land over it, shut in), the places it can walk to are tried as take-offs.
    function E:walk_first(flying)
        local worm = turn.worm
        local left = ai.turn_status():time_remaining()
        if not self.walks then
            self.walks, self.walk_at = {}, 0
            if not turn.jet_walked then
                self.walk_reach = nav.reach(worm, { seconds = left * M.walk_share })
                local spots = self.walk_reach.ground:spots(M.walk_step)
                local count = math.min(M.walk_tries, #spots)
                for i = 1, count do self.walks[i] = spots[count == 1 and 1 or 1 + math.floor((i - 1) * (#spots - 1) / (count - 1))] end
            end
        end
        self.walk_at = self.walk_at + 1
        local from = self.walks[self.walk_at]
        if from then
            local after = nav.reach(from, { fuel_scale = flying.fuel_scale, seconds = math.max(1, left - (from.frames or 0) / 50) })
            local spot, score = scoring.best(after.air:spots(8), turn.enemies)
            if spot and (not self.walk_best or score > self.walk_best.score) then self.walk_best = { from = from, spot = spot, score = score } end
            return nil
        end
        local best = self.walk_best
        local gain = best and best.score - scoring.spot({ x = worm.x, y = worm.y }, turn.enemies) or 0
        if gain < M.min_gain then return 0 end
        self.plan = { walk = true, reach = self.walk_reach, spot = best.from }
        self.note = string.format("nothing to fly to from here: walk to %d,%d and take off there for %d,%d, spot score %.2f", best.from.x, best.from.y, best.spot.x, best.spot.y, best.score)
        return gain * M.walk_worth
    end

    -- The score is how much better the best spot is than where the worm stands.
    function E:evaluate()
        local worm = turn.worm
        local flying = profiles.flying(turn)
        if self.walks then return self:walk_first(flying) end
        local reach = nav.reach(worm, { fuel_scale = flying.fuel_scale })
        local spot, score = scoring.best(reach.air:spots(8), turn.enemies)
        if not spot then
            self.note = "nothing to fly to"
            -- A worm with a jet pack and nowhere at all to fly is kept with its land for study, once a turn.
            if ai.repro and not turn.no_flight_kept then
                turn.no_flight_kept = true
                ai.repro("jetpack_nothing", { worm = worm, enemies = turn.enemies, fuel_scale = flying.fuel_scale, ground_spots = #reach.ground:spots(8), stand = nav.stand(worm) or false })
            end
            return self:walk_first(flying)
        end
        local gain = score - scoring.spot({ x = worm.x, y = worm.y }, turn.enemies)
        if gain < M.min_gain then
            self.note = string.format("no spot is better by %.2f (best gain %.2f)", M.min_gain, gain)
            return 0
        end
        self.plan = { reach = reach, spot = spot }
        self.note = string.format("to %d,%d, spot score %.2f, %d frames%s", spot.x, spot.y, score, spot.frames, flying.fuel_scale > 1 and string.format(", counting on %d%% of its fuel", math.floor(flying.fuel_scale * 100 + 0.5)) or "")
        return gain
    end

    function E:build()
        local plan = self.plan
        return {
            initial = plan.walk and "walk" or "fly",
            states = {
                -- Walks to the take-off, then the turn is planned again from there.
                walk = {
                    enter = function(t)
                        t.jet_walked = true
                        plan.move = plan.reach.ground:move_to(plan.spot)
                    end,
                    update = function(t)
                        if plan.move.running then return end
                        t.note = string.format("walked to %d,%d to take off (move %s)", math.floor(t.worm.x), math.floor(t.worm.y), plan.move.status)
                        return "await_ready"
                    end,
                },
                fly = {
                    enter = function(t)
                        plan.move = plan.reach.air:move_to(plan.spot, { free_jetpack = t.free_jetpack and t.worm:ammo("jet_pack") == 0, flight_speed = profiles.flying(t).speed })
                    end,
                    update = function(t)
                        local move = plan.move
                        if move.running then return end
                        t.ok = move.status == "done"
                        if not t.ok then return recover.failed(t, M.name, "move " .. move.status .. " (" .. tostring(move.reason) .. ")", move) end
                        t.result = "landed on the spot"
                        return "finish"
                    end,
                },
            },
        }
    end

    return E
end

return M
