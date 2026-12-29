-- Makes the actions that shoot or throw a weapon from the ground: go to a firing spot, fire, retreat on foot.
-- Firing spots are looked for among the spots the worm can walk and jump to first, and only when none gives a shot among those it can fly to.
-- The shot itself is worked out by ai.shot, which flies tries through the land.

local pause = require("pause")
local scoring = require("scoring")
local worms = require("worms")
local profiles = require("profiles")
local recover = require("recover")

local M = {}

M.max_spots = 12       -- Firing spots tried per search, spread over the reach by travel time.
M.max_targets = 2      -- Enemies tried per firing spot, nearest first.
M.spot_step = 12       -- Pixels between the spots asked of a reach.
M.spots_per_frame = 2  -- Firing spots rated in one frame of planning, unless the action says (a shell is worked out faster than a throw).
M.min_hit = 0.35       -- Lowest hit quality (1 = goes off on the target, 0 = hurts_within pixels away) worth a turn.
M.graze_penalty = 0.3  -- Hit quality a shot loses for passing close by land in flight.
M.bounce_penalty = 0.05 -- Hit quality a grenade loses for each bounce after the first: a small change in the land changes every bounce after it.
M.repro_off = 20       -- Pixels off its plan at which a shot is kept as a repro record.
M.attack_share = 0.6   -- What a perfect hit is worth by itself; the rest of the score is the retreat spot's.
M.fire_seconds = 3     -- Turn time kept for aiming and firing after the move to the firing spot.
M.retreat_percent = 60 -- Share of the retreat time the retreat is planned with.
M.settle_frames = 15   -- Frames the worm must stand still before it fires.
M.use_tries = 25       -- Frames the weapon is tried for.
M.trace = false        -- Log every frame of the shot.
-- What became of a shot tried from a firing spot, as the notes name it.
M.reasons = { no_flight = "with no flight that stays on the map", misses = "going off too far from the target", too_close = "going off too near the shooter",
    ally = "going off by a team mate", late = "spots too far to get to", crowded = "with another worm on the shooter" }
M.crowd_x, M.crowd_y = 9, 14 -- Another worm this near the shooter across and up or down overlaps it: what is fired goes off on it at once.
M.solve_ms, M.solves = 0, 0 -- Time spent in ai.shot and the number of calls, for the log.
M.verbose = true       -- Log where each shot was last seen against where it was planned to go off.

local watched -- The shot being followed: { weapon, planned = {x, y}, last = {x, y} }.

wa.on.missile_frame(function(m)
    if not watched or m.weapon ~= watched.weapon then return end
    watched.last = { x = m.x, y = m.y }
    if #watched.real < 400 then watched.real[#watched.real + 1] = { math.floor(m.x), math.floor(m.y) } end
    if m.phase ~= "post" then return end
    watched.frames = (watched.frames or 0) + 1
    local model = watched.path and watched.path[watched.frames]
    if model and not watched.parted and scoring.distance(model, m) > 3 then
        watched.parted = true
        wa.log(string.format("BRAIN shot check: frame %d: real %.1f,%.1f (speed %.2f,%.2f; a frame before %s), model %.1f,%.1f", watched.frames, m.x, m.y, m.vx, m.vy,
            watched.before or "-", model.x, model.y))
    end
    -- The land around each of the first bounces, with the place a frame before (b) and after (a).
    if M.trace and watched.was and (math.abs(m.vx - watched.was.vx) > 0.01 or math.abs(m.vy - watched.was.vy - 0.24) > 0.01) and (watched.shown or 0) < 4 and nav.ready() then
        watched.shown = (watched.shown or 0) + 1
        local b, cx, cy = watched.was, math.floor(m.x), math.floor(m.y)
        wa.log(string.format("BRAIN land at frame %d: before %.1f,%.1f speed %.2f,%.2f; after %.1f,%.1f speed %.2f,%.2f; map centre %d,%d", watched.frames, b.x, b.y, b.vx, b.vy, m.x, m.y,
            m.vx, m.vy, cx, cy))
        for y = cy - 12, cy + 12 do
            local row = {}
            for x = cx - 20, cx + 20 do
                local c = nav.solid(x, y) and "#" or "."
                if x == math.floor(b.x) and y == math.floor(b.y) then c = "b" end
                if x == cx and y == cy then c = "a" end
                row[#row + 1] = c
            end
            wa.log("BRAIN land " .. table.concat(row))
        end
    end
    watched.was = { x = m.x, y = m.y, vx = m.vx, vy = m.vy }
    watched.before = string.format("%.1f,%.1f speed %.2f,%.2f", m.x, m.y, m.vx, m.vy)
end)

local function report()
    if not watched then return end
    if watched.last then
        wa.log(string.format("BRAIN shot check: %s planned to go off at %d,%d, last seen at %d,%d (%d px off)", watched.weapon, watched.planned.x, watched.planned.y,
            math.floor(watched.last.x), math.floor(watched.last.y), math.floor(scoring.distance(watched.planned, watched.last))))
        -- A shot that went off far from its plan is kept with its land for study.
        local off = scoring.distance(watched.planned, watched.last)
        if ai.repro and off > M.repro_off then
            ai.repro("shot_off", { weapon = watched.weapon, from = watched.from, planned = watched.planned, last = { x = math.floor(watched.last.x), y = math.floor(watched.last.y) }, off = off,
                shot = watched.shot, wind = watched.wind, path = watched.path, real = watched.real }, true)
        end
    end
    watched = nil
end

local function point(p) return { x = math.floor(p.x), y = math.floor(p.y) } end

-- Up to `count` of the spots, spread evenly over them in order of travel time.
local function spread(spots, count)
    table.sort(spots, function(a, b) return (a.frames or 0) < (b.frames or 0) end)
    if #spots <= count then return spots end
    local list = {}
    for i = 0, count - 1 do list[#list + 1] = spots[1 + math.floor(i * (#spots - 1) / (count - 1))] end
    return list
end

local function nearest(list, to, count)
    local sorted = {}
    for _, item in ipairs(list) do sorted[#sorted + 1] = item end
    table.sort(sorted, function(a, b) return scoring.distance(a, to) < scoring.distance(b, to) end)
    for i = #sorted, count + 1, -1 do sorted[i] = nil end
    return sorted
end

-- Whether another worm's body overlaps a worm standing at a place.
local function crowded(from, worm)
    for _, other in ipairs(wa.worms.all()) do
        if (not worm or other.id ~= worm.id) and math.abs(other.x - from.x) < M.crowd_x and math.abs(other.y - from.y) < M.crowd_y then return true end
    end
    return false
end

local function near_any(list, to, within)
    for _, item in ipairs(list) do
        if scoring.distance(item, to) < within then return true end
    end
    return false
end

function M.action(config)
    local A = { name = config.name, weapon = config.weapon }

    function A.usable(turn)
        if turn.worm:ammo(config.weapon) == 0 then return false, "no " .. config.weapon end
        if turn.gave_up and turn.gave_up[config.name] then return false, "had no shot from the spot it went to" end
        return true
    end

    -- The best shot from a position at any of the nearest enemies, with its hit quality; nil when none is worth it.
    -- `tried` (optional) gets one entry per target saying how its shot came out, for the notes and repro records.
    -- How good a shot is, and how far off it may be fired, come from the worm's profile for the weapon's skill (profiles.mind).
    local function aim(from, turn, tried)
        local best
        local mind = turn.mind or profiles.mind(turn, config.skill)
        -- A worm with no foresight does not pick its shots for how they hold up under its own aim error.
        local foreseen = mind.traits.foresight > 0 and mind.aim_error or nil
        local packed = crowded(from, turn.worm)
        for _, target in ipairs(nearest(turn.enemies, from, M.max_targets)) do
            local started = ai.clock_ms()
            -- A shell fired to dig is rated by its miss alone.
            local rate = not config.blast and mind.rate_shot({ from = from, target = target, allies = turn.allies or {}, hurts_within = config.hurts_within, keep_clear = config.keep_clear }) or nil
            -- A homing weapon has a solver of its own; its marker goes on the enemy.
            local shot
            -- A worm that does not think hard takes a rough solve: a few flights, or a single guess.
            local fast = mind.traits.solver
            if packed then shot = nil
            elseif config.homing then shot = ai.homing_shot(from, target, { weapon = config.weapon, rate = rate, fast = fast })
            else shot = ai.shot(from, target, { weapon = config.weapon, wind = wa.world.wind(), error = foreseen, rate = rate, fast = fast }) end
            M.solve_ms, M.solves = M.solve_ms + ai.clock_ms() - started, M.solves + 1
            local why = packed and "crowded" or "no_flight"
            if shot then
                -- A shot that passes close by land on its way is worth less: the real one may clip it.
                -- The profile's own value of the shot; a shell fired to dig has none.
                local hit = (shot.value or 1 - (shot.expected_miss or shot.miss) / config.hurts_within) - (shot.grazes and M.graze_penalty or 0) - math.max(0, (shot.bounces or 0) - 1) * M.bounce_penalty
                local missed = hit < M.min_hit
                if config.blast then
                    -- Digging with the shell: any hole that is well nearer to the enemy than the worm is counts, the nearer the better.
                    local away = scoring.distance(from, target)
                    missed = shot.miss > away - config.min_gain
                    hit = config.hole_value * scoring.clamp(1 - shot.miss / math.max(away, 1))
                end
                -- A worm that does not mind friendly fire fires by a team mate; none fires where it means to hit itself.
                why = missed and "misses" or math.min(scoring.distance(shot, from), foreseen and shot.closest or 1e9) < config.keep_clear and "too_close"
                    or mind.traits.friendly_fire > 0 and near_any(turn.allies, shot, config.keep_clear) and "ally" or "ok"
                if why == "ok" and (not best or hit > best.hit) then best = { shot = shot, target = target, hit = hit } end
            end
            if tried then
                tried[#tried + 1] = { target = target.id, distance = math.floor(scoring.distance(from, target)), sees = nav.sees(from, target), why = why,
                    miss = shot and math.floor(shot.miss), x = shot and shot.x, y = shot and shot.y }
            end
        end
        return best
    end
    A.aim = aim

    function A.evaluator(turn)
        local E = { plan = nil, note = "", info = { spots = {} }, why = {} }
        local retreat_seconds = math.max(ai.turn_status():retreat_time(false) or 3, 1) * M.retreat_percent / 100

        local reach, queue, via, best
        local at = 0

        -- Rates one firing spot: the hit quality of its best shot plus the retreat spot's score.
        local function try(spot)
            local frames_left = (ai.turn_status():time_remaining() - M.fire_seconds) * 50
            local entry = { x = spot.x, y = spot.y, frames = spot.frames or 0, via = via, shots = {} }
            E.info.spots[#E.info.spots + 1] = entry
            local late = (spot.frames or 0) > frames_left
            entry.late = late or nil
            -- A worm stands anywhere within the spot's pixel: the middle is the best guess.
            local found = not late and aim({ x = spot.x + 0.5, y = spot.y }, turn, entry.shots)
            for _, shot in ipairs(entry.shots) do E.why[shot.why] = (E.why[shot.why] or 0) + 1 end
            if late then E.why.late = (E.why.late or 0) + 1 end
            if not found then return end
            local blast = found.shot
            local retreat, retreat_score = scoring.best(nav.reach(point(spot), { seconds = retreat_seconds }).ground:spots(M.spot_step), turn.enemies,
                function(s) return scoring.distance(s, blast) >= config.keep_clear end)
            if not retreat then retreat, retreat_score = spot, scoring.spot(spot, turn.enemies) end
            local score = M.attack_share * found.hit + (1 - M.attack_share) * retreat_score
            if best and score <= best.score then return end
            best = { via = via, spot = spot, shot = found.shot, target = found.target, target_at = point(found.target), hit = found.hit, retreat = retreat,
                retreat_score = retreat_score, score = score }
        end

        -- Works for one frame and returns nil until it is done: the first call lists the ground spots, each later one rates spots_per_frame of them.
        function E:evaluate()
            local worm = turn.worm
            if not queue then
                report()
                turn.allies = turn.allies or worms.allies(worm)
                reach = nav.reach(worm)
                local spots = reach.ground:spots(M.spot_step)
                local here = nav.stand(worm)
                if here then
                    here.frames = 0
                    spots[#spots + 1] = here
                end
                queue, via = spread(spots, M.max_spots), "ground"
                return nil
            end
            if at < #queue then
                for _ = 1, config.spots_per_frame or M.spots_per_frame do
                    at = at + 1
                    if queue[at] then try(queue[at]) end
                end
                return nil
            end
            -- Only a worm with no shot from the ground it can get to looks at flying; listing the air spots is a frame's work by itself.
            if not best and via == "ground" and not config.ground_only and (turn.free_jetpack or worm:ammo("jet_pack") ~= 0) and reach:has_air() then
                queue, via, at = spread(reach.air:spots(M.spot_step), M.max_spots), "air", 0
                return nil
            end
            local plan = best
            if not plan then
                -- What became of the shots tried says why: mostly out of range, behind land, or too near to be safe.
                local parts = {}
                for _, name in ipairs({ "no_flight", "misses", "too_close", "ally", "late", "crowded" }) do
                    if self.why[name] then parts[#parts + 1] = string.format("%d %s", self.why[name], M.reasons[name]) end
                end
                self.info.why = self.why
                self.note = string.format("no firing spot with a shot at an enemy from %d spots (%s)", #self.info.spots, #parts > 0 and table.concat(parts, ", ") or "nothing tried")
                return 0
            end
            plan.reach = reach
            wa.log(string.format("BRAIN %s solves: %d in %.1f ms", config.name, M.solves, M.solve_ms))
            M.solve_ms, M.solves = 0, 0
            plan.stay = scoring.distance(plan.spot, worm) < 4
            self.plan = plan
            self.note = string.format("%s to %d,%d (%d frames), worm %d at %d,%d with aim %.3f power %.2f%s, going off %d px from it (hit %.2f), then to %d,%d (spot score %.2f)",
                plan.stay and "stay" or plan.via == "air" and "fly" or "walk", plan.spot.x, plan.spot.y, plan.spot.frames or 0, plan.target.id, plan.target_at.x, plan.target_at.y,
                plan.shot.aim, plan.shot.power, plan.shot.fuse and (" fuse " .. plan.shot.fuse) or "", math.floor(plan.shot.miss), plan.hit, plan.retreat.x, plan.retreat.y,
                plan.retreat_score)
            return plan.score
        end

        function E:build()
            local plan = self.plan
            local function failed(t, text)
                t.result = text
                return "finish"
            end
            -- Where the target is now; where it was planned for when it is gone.
            local function target_now()
                for _, worm in ipairs(wa.worms.all()) do
                    if worm.id == plan.target.id then return point(worm) end
                end
                return plan.target_at
            end
            return {
                initial = "go",
                states = {
                    -- Moving to the firing spot.
                    go = {
                        enter = function(t)
                            if plan.stay then return end
                            if plan.via == "air" then plan.move = plan.reach.air:move_to(plan.spot, { free_jetpack = t.free_jetpack and t.worm:ammo("jet_pack") == 0 })
                            else plan.move = plan.reach.ground:move_to(plan.spot, { within = 1 }) end
                        end,
                        update = function(t)
                            if not plan.move or plan.move.status == "done" then return "aim" end
                            if not plan.move.running then return recover.failed(t, config.name, "move to the firing spot " .. plan.move.status .. " (" .. tostring(plan.move.reason) .. ")", plan.move) end
                        end,
                    },
                    aim = pause.state(pause.before_action, "fire"),
                    -- Standing at the firing spot: the shot is worked out again from where the worm really is.
                    fire = {
                        enter = function(t) plan.still, plan.tries, plan.at = 0, 0, point(t.worm) end,
                        update = function(t)
                            local at = point(t.worm)
                            plan.still = (at.x == plan.at.x and at.y == plan.at.y) and plan.still + 1 or 0
                            plan.at = at
                            if plan.still < M.settle_frames or not nav.ready() then return end
                            if not plan.fired_shot then
                                -- A throw starts at the worm's exact place, and a part of a pixel there changes where it bounces.
                                plan.exact = { x = t.worm.x, y = t.worm.y }
                                local found = aim(plan.exact, { worm = t.worm, enemies = { target_now() }, allies = worms.allies(t.worm), mind = profiles.mind(t, config.skill) })
                                -- The plan was made for the spot's pixel, and the part of a pixel the worm stands on can undo it: then any enemy will do.
                                if not found then found = aim(plan.exact, { worm = t.worm, enemies = worms.enemies(t.worm), allies = worms.allies(t.worm), mind = profiles.mind(t, config.skill) }) end
                                if not found then
                                    -- The rest of the turn is planned again from here, without this weapon.
                                    t.gave_up = t.gave_up or {}
                                    t.gave_up[config.name] = true
                                    t.note = string.format("%s: no shot from %d,%d, where the worm ended up", config.name, at.x, at.y)
                                    wa.log(string.format("BRAIN turn %d: %s, planning again", t.number or 0, t.note))
                                    return "await_ready"
                                end
                                -- The worm's aim error goes on whether or not it planned for it.
                                plan.aim_error = profiles.mind(t, config.skill).aim_error
                                plan.fired_shot = plan.aim_error and ai.apply_aim_error(found.shot, plan.aim_error) or found.shot
                            end
                            local shot = plan.fired_shot
                            -- A homing weapon is used in two steps, as a player does it: the marker is placed, and after a moment the weapon is fired.
                            if config.homing and not plan.marked then
                                local set, set_why = ai.target(t.worm, config.weapon, shot.marker)
                                if not set then return failed(t, config.weapon .. " took no marker (" .. tostring(set_why) .. ")") end
                                plan.marked, plan.mark_wait = true, pause.frames(pause.before_action)
                                return
                            end
                            if config.homing and plan.mark_wait > 0 then
                                plan.mark_wait = plan.mark_wait - 1
                                return
                            end
                            local ok, why = ai.use(t.worm, config.weapon, { aim = shot.aim, power = shot.power, facing = shot.facing, fuse = shot.fuse, charge = true })
                            if ok then
                                t.ok = true
                                if M.verbose then
                                    watched = { weapon = config.weapon, planned = { x = shot.x, y = shot.y }, from = { x = at.x, y = at.y }, shot = shot, wind = wa.world.wind(), real = {} }
                                    -- The land as it is before the shot, for the record of one that goes wrong.
                                    if ai.repro_mark then ai.repro_mark() end
                                    if config.homing then
                                        watched.path = ai.homing_path(plan.exact, { weapon = config.weapon, marker = shot.marker, aim = shot.aim, power = shot.power, facing = shot.facing })
                                    else
                                        watched.path = ai.shot_path(plan.exact, { weapon = config.weapon, aim = shot.aim, power = shot.power, facing = shot.facing, wind = wa.world.wind() })
                                    end
                                    -- A shot fired off its aim is checked against the model's flight of what was fired, not against the plan.
                                    local ends = not config.homing and plan.aim_error and (watched.path[shot.fuse and shot.fuse * 50 or #watched.path])
                                    if ends then watched.planned = { x = math.floor(ends.x), y = math.floor(ends.y) } end
                                end
                                return "charge"
                            end
                            plan.tries = plan.tries + 1
                            if why ~= "busy" or plan.tries >= M.use_tries then return failed(t, config.weapon .. " refused (" .. tostring(why) .. ")") end
                        end,
                    },
                    -- The fire key is held while the power bar fills; the pause starts once the shot has left.
                    charge = { update = function() if not ai.is_using() then return "watch" end end },
                    watch = pause.state(pause.after_action, "retreat"),
                    -- Fired: once the retreat time runs, walk to the best scoring spot it allows.
                    retreat = {
                        enter = function() plan.waited = 0 end,
                        update = function(t)
                            local shot = plan.fired_shot
                            local fired = string.format("fired %s from %d,%d at worm %d (aim %.3f, power %.2f, to go off at %d,%d)", config.weapon, plan.at.x, plan.at.y, plan.target.id,
                                shot.aim, shot.power, shot.x, shot.y)
                            if plan.retreat_move then
                                if plan.retreat_move.running then return end
                                t.result = fired .. (plan.retreat_move.status == "done" and " and reached the retreat spot"
                                    or " but the retreat " .. plan.retreat_move.status .. " (" .. tostring(plan.retreat_move.reason) .. ")")
                                return "finish"
                            end
                            plan.waited = plan.waited + 1
                            if not ai.turn_status():is_in_retreat_time() or not nav.ready() then
                                if plan.waited > 100 then return failed(t, fired .. "; no retreat time followed") end
                                return
                            end
                            local reach = nav.reach(t.worm, { seconds = ai.turn_status():time_remaining() * M.retreat_percent / 100 })
                            local spot = scoring.best(reach.ground:spots(M.spot_step), worms.enemies(t.worm), function(s) return scoring.distance(s, shot) >= config.keep_clear end)
                            if not spot or scoring.distance(spot, t.worm) < 4 then return failed(t, fired .. " and stayed") end
                            plan.retreat_move = reach.ground:move_to(spot)
                            t.note = string.format("%s, retreating to %d,%d, %d frames away, with %.1f s left", fired, spot.x, spot.y, spot.frames or 0, ai.turn_status():time_remaining())
                        end,
                    },
                },
            }
        end

        return E
    end

    return A
end

return M
