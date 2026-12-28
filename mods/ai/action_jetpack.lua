-- Action "jetpack": fly to the best scoring spot the jet pack gets to.
-- An action is a module with usable(turn) and evaluator(turn).
-- An evaluator has evaluate(), which returns a score from 0 to 1 and keeps the best plan it found in `plan`, and build(), which makes the execute states from that plan.
-- evaluate() is called once a frame until it returns a number, so one that has more to do than fits a frame returns nil and goes on at the next call.

local profiles = require("profiles")
local recover = require("recover")
local scoring = require("scoring")

local M = { name = "jetpack" }

M.min_gain = 0.15 -- A flight is only worth it for a spot this much better than where the worm stands.

-- Whether the worm has what the action needs; false comes with the reason.
function M.usable(turn)
    if not turn.free_jetpack and turn.worm:ammo("jet_pack") == 0 then return false, "no jet pack" end
    return true
end

function M.evaluator(turn)
    local E = { plan = nil, note = "" }

    -- The score is how much better the best spot is than where the worm stands.
    function E:evaluate()
        local worm = turn.worm
        local flying = profiles.flying(turn)
        local reach = nav.reach(worm, { fuel_scale = flying.fuel_scale })
        local spot, score = scoring.best(reach.air:spots(8), turn.enemies)
        if not spot then
            self.note = "nothing to fly to"
            -- A worm with a jet pack and nowhere at all to fly is kept with its land for study, once a turn.
            if ai.repro and not turn.no_flight_kept then
                turn.no_flight_kept = true
                ai.repro("jetpack_nothing", { worm = worm, enemies = turn.enemies, fuel_scale = flying.fuel_scale, ground_spots = #reach.ground:spots(8), stand = nav.stand(worm) or false })
            end
            return 0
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
            initial = "fly",
            states = {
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
