-- Action "jetpack_attack": fly over an enemy, let dynamite go, and fly on to the best scoring spot the retreat time allows.
-- An action is a module with usable(turn) and evaluator(turn).
-- An evaluator has evaluate(), which returns a score from 0 to 1 and keeps the best plan it found in `plan`, and build(), which makes the execute states from that plan.
-- evaluate() is called once a frame until it returns a number, so one that has more to do than fits a frame returns nil and goes on at the next call.

local pause = require("pause")
local profiles = require("profiles")
local recover = require("recover")
local scoring = require("scoring")
local worms = require("worms")

local M = { name = "jetpack_attack" }

M.weapon = "dynamite"
M.heights = { 40, 60, 90, 130 } -- Pixels above the target tried for the drop point, lowest first.
M.max_targets = 4               -- Only the nearest enemies are planned for.
M.attack_share = 0.5            -- What a drop on an enemy is worth by itself; the rest of the score is the retreat spot's.
M.drop_tries = 10               -- Frames the drop is tried for at the drop point.
M.steady_speed = 0.1            -- Pixels a frame sideways under which the worm counts as hovering: dynamite keeps the worm's speed when let go.
M.ally_clear = 152              -- Pixels a team mate must be from the target: the dynamite's blast.
M.steady_frames = 80            -- The drop is made after this many frames at the drop point even when the worm still drifts.
M.chain = 110                   -- Pixels from the target within which the dynamite sets off an oil drum or a mine.
M.mine_blast = 102              -- Pixels a mine set off that way hurts within.

-- Whether the worm has what the action needs; false comes with the reason.
function M.usable(turn)
    if not turn.free_jetpack and turn.worm:ammo("jet_pack") == 0 then return false, "no jet pack" end
    if turn.worm:ammo(M.weapon) == 0 then return false, "no " .. M.weapon end
    return true
end

-- The reach through the lowest drop point over a target the worm can fly to; without one, why the last height tried failed.
local function over(worm, target, flying)
    local problem
    for _, up in ipairs(M.heights) do
        local reach = nav.reach(worm, { drop_at = { x = math.floor(target.x) + flying.drop_off, y = math.floor(target.y) - up }, fuel_scale = flying.fuel_scale })
        if reach.drop then return reach end
        problem = reach.drop_problem
    end
    return nil, problem
end

function M.evaluator(turn)
    local E = { plan = nil, note = "" }

    -- For each of the nearest enemies: a drop point over it and the best retreat spot out of the blast.
    function E:evaluate()
        local worm = turn.worm
        local targets = {}
        for _, enemy in ipairs(turn.enemies) do targets[#targets + 1] = enemy end
        table.sort(targets, function(a, b) return scoring.distance(a, worm) < scoring.distance(b, worm) end)
        local flying = profiles.flying(turn)
        -- A worm that minds friendly fire leaves an enemy with a team mate in the blast; a dim one does not look.
        local allies = profiles.mind(turn).traits.friendly_fire > 0 and worms.allies(worm) or {}
        local sees = profiles.mind(turn).traits.drums
        local best
        local problems = {}
        for i = 1, math.min(#targets, M.max_targets) do
            local target = targets[i]
            local friend
            for _, ally in ipairs(allies) do
                if scoring.distance(ally, target) <= M.ally_clear then friend = ally end
            end
            -- What the dynamite would set off, for a worm that looks: a drum's fire goes anywhere, a mine is one more blast.
            local drum
            local mines = {}
            for _, thing in ipairs(sees and scoring.explosives() or {}) do
                if scoring.distance(thing, target) <= M.chain then
                    if thing.kind == "drum" then drum = thing else mines[#mines + 1] = thing end
                end
            end
            for _, mine in ipairs(mines) do
                for _, ally in ipairs(allies) do
                    if scoring.distance(ally, mine) <= M.mine_blast then friend = ally end
                end
            end
            local function clear(s)
                if scoring.distance(s, target) <= scoring.blast_radius * flying.blast_care then return false end
                for _, mine in ipairs(mines) do
                    if scoring.distance(s, mine) <= M.mine_blast then return false end
                end
                return true
            end
            local reach, problem
            if friend then problem = "has team mate " .. friend.id .. " in the blast"
            elseif drum then problem = string.format("has an oil drum %d px from it", math.floor(scoring.distance(drum, target)))
            else reach, problem = over(worm, target, flying) end
            if reach then
                local spot, score = scoring.best(reach.air:spots(8), turn.enemies, clear)
                if spot and (not best or score > best.spot_score) then best = { reach = reach, target = target, spot = spot, spot_score = score } end
                if not spot then problems[#problems + 1] = "worm " .. target.id .. " no retreat spot in time" end
            else
                problems[#problems + 1] = "worm " .. target.id .. " " .. tostring(problem)
            end
        end
        if not best then
            self.note = #problems > 0 and table.concat(problems, ", ") or "no enemy"
            return 0
        end
        self.plan = best
        self.note = string.format("worm %d at %d,%d, drop at %d,%d after %d frames, retreat to %d,%d (spot score %.2f, %d frames in all, %d px from the target)",
            best.target.id, math.floor(best.target.x), math.floor(best.target.y), best.reach.drop.x, best.reach.drop.y, best.reach.drop.frames, best.spot.x, best.spot.y,
            best.spot_score, best.spot.frames, math.floor(scoring.distance(best.spot, best.target)))
        return M.attack_share + (1 - M.attack_share) * best.spot_score
    end

    function E:build()
        local plan = self.plan
        local function dropped()
            return string.format("dropped %s at %d,%d (%d px across from worm %d, sideways speed %.2f)", M.weapon, plan.dropped_at.x, plan.dropped_at.y,
                math.floor(math.abs(plan.dropped_at.x - plan.target.x)), plan.target.id, plan.drop_speed or 0)
        end
        local function failed(t)
            local text = "move " .. plan.move.status .. " (" .. tostring(plan.move.reason) .. ")"
            -- The attack was made: the turn counts, and the retreat that failed is said beside it.
            if plan.dropped_at then text = dropped() .. " but the retreat failed: " .. text end
            return recover.failed(t, M.name, text, plan.move)
        end
        return {
            initial = "approach",
            states = {
                -- Flying to the drop point.
                approach = {
                    enter = function(t)
                        plan.move = plan.reach.air:move_to(plan.spot, { free_jetpack = t.free_jetpack and t.worm:ammo("jet_pack") == 0, hold_at_drop = true, flight_speed = profiles.flying(t).speed })
                    end,
                    update = function(t)
                        if not plan.move.running then return failed(t) end
                        if plan.move.at_drop then return "steady" end
                    end,
                },
                -- Hovering over the target until the worm no longer moves sideways, so the dynamite falls straight.
                steady = {
                    enter = function() plan.hovered, plan.wait = 0, pause.frames(pause.before_drop) end,
                    update = function(t)
                        if not plan.move.running then return failed(t) end
                        plan.hovered = plan.hovered + 1
                        local flying = profiles.flying(t)
                        local still = math.abs(t.worm.vx) <= (flying.steady_speed or M.steady_speed)
                        if (still and plan.hovered >= plan.wait) or plan.hovered >= (flying.steady_frames or M.steady_frames) or not plan.move.holding then
                            plan.drop_speed = t.worm.vx
                            return "drop"
                        end
                    end,
                },
                -- At the drop point: let the weapon go.
                drop = {
                    enter = function() plan.tries = 0 end,
                    update = function(t)
                        if not plan.move.running then return failed(t) end
                        local ok, why = ai.use(t.worm, M.weapon)
                        if ok then
                            plan.dropped_at = { x = math.floor(t.worm.x), y = math.floor(t.worm.y) }
                            -- Set now, since the turn may end before the retreat does.
                            t.ok = true
                            t.result = dropped() .. " but the turn ended before the retreat did"
                            return "watch"
                        end
                        plan.tries = plan.tries + 1
                        if why ~= "busy" or plan.tries >= M.drop_tries then
                            -- No attack this turn: the flight goes on to the spot all the same.
                            plan.refused = why
                            return "retreat"
                        end
                    end,
                },
                watch = pause.state(pause.after_drop, "retreat"),
                -- Flying on to the spot, and any ground moves after the landing.
                retreat = {
                    enter = function() plan.move:release() end,
                    update = function(t)
                        if plan.move.running then return end
                        if plan.move.status ~= "done" then return failed(t) end
                        if plan.dropped_at then
                            t.result = dropped() .. " and reached the spot"
                        else
                            t.result = "reached the spot, but the drop was refused (" .. tostring(plan.refused) .. ")"
                        end
                        return "finish"
                    end,
                },
            },
        }
    end

    return E
end

return M
