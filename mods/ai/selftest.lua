-- Exercises the nav API once a turn and logs what it finds. A line starting with "SELFTEST FAIL" is a bug.

local worms = require("worms")

local M = {}

local problems = 0

local function check(ok, what)
    if ok then return end
    problems = problems + 1
    wa.log("SELFTEST FAIL: " .. what)
end

local function check_set(name, set, other, worm)
    local t0 = ai.clock_ms()
    local areas, spans, spots = set:areas(), set:spans(), set:spots(16)
    local ms = ai.clock_ms() - t0
    local columns = 0
    for _, span in ipairs(spans) do
        columns = columns + span.x1 - span.x0 + 1
        check(span.x0 <= span.x1 and span.frames ~= nil, name .. " span is malformed")
    end
    local length = 0
    for _, area in ipairs(areas) do length = length + area.length end
    check(length == columns, string.format("%s: areas hold %d columns, spans %d", name, length, columns))

    local routed, moves = 0, 0
    for i, spot in ipairs(spots) do
        check(set:contains(spot), name .. " spot is not contained in its own set")
        check(set:frames_at(spot) == spot.frames, name .. " frames_at differs from the spot's frames")
        if other then check(not other:contains(spot), name .. " spot is also in the other set") end
        if i % 4 == 1 then
            local route = set:route(spot)
            check(route ~= nil, string.format("%s: no route to %d,%d", name, spot.x, spot.y))
            if route then
                routed = routed + 1
                local list, frames = route, 0
                if route.flight then
                    list = route.after
                    frames = route.flight.frames
                    check(#route.flight.points >= 2 and route.flight.fuel > 0, name .. " flight is malformed")
                end
                for _, move in ipairs(list) do frames = frames + move.frames end
                moves = moves + #list
                local last = list[#list]
                if last then
                    check(last.to.x == spot.x and last.to.y == spot.y, string.format("%s: route ends at %d,%d, wanted %d,%d", name, last.to.x, last.to.y, spot.x, spot.y))
                end
                check(frames == spot.frames, string.format("%s: route takes %d frames, the spot says %d", name, frames, spot.frames))
            end
        end
    end
    local near = set:nearest(worm)
    check((near ~= nil) == (#spans > 0), name .. " nearest disagrees with the spans")
    wa.log(string.format("  %s: %d areas, %d spans, %d columns, %d spots; %d routes (%d moves); listed in %.2f ms", name, #areas, #spans, columns, #spots, routed, moves, ms))
    return spans, spots
end

function M.run(worm)
    local t0 = ai.clock_ms()
    local reach = nav.reach(worm)
    local reach_ms = ai.clock_ms() - t0
    local enemies = worms.enemies(worm)
    wa.log(string.format("turn of worm %d (team %d) at %d,%d: %d enemies, %s s left; reach in %.2f ms",
        worm.id, worm.team, math.floor(worm.x), math.floor(worm.y), #enemies, tostring(ai.turn_status():time_remaining()), reach_ms))

    local spans, spots = check_set("ground", reach.ground, nil, worm)
    check(reach.ground == reach.ground, "reach.ground is a new object each time")

    -- Visibility of the whole reach, of one area, one span and one spot.
    t0 = ai.clock_ms()
    local seen = nav.visible(reach, enemies)
    local seen_ms = ai.clock_ms() - t0
    local exposed, hidden = seen:exposed(), seen:hidden()
    check(#exposed + #hidden == #seen:spans(), "exposed and hidden do not add up to the spans")
    local columns = 0
    for _, span in ipairs(seen:spans()) do columns = columns + span.x1 - span.x0 + 1 end
    local total = 0
    for _, span in ipairs(spans) do total = total + span.x1 - span.x0 + 1 end
    check(columns == total, string.format("visibility covers %d columns, the reach has %d", columns, total))
    wa.log(string.format("  seen by the enemies: %.0f%% (%d exposed spans, %d hidden) in %.2f ms", seen:fraction() * 100, #exposed, #hidden, seen_ms))

    if #enemies > 0 and #spots > 0 then
        local one = nav.visible(reach.ground, enemies[1], {by = true})
        check(one:fraction() <= seen:fraction() + 0.0001, "one enemy sees more than all of them")
        local by_all = nav.visible(reach, enemies, {by = true})
        check(math.abs(by_all:fraction() - seen:fraction()) < 0.0001, "by = true changes what is seen")
        for _, span in ipairs(by_all:exposed()) do check(#span.by >= 1, "an exposed span names no eye") end
        local spot = spots[1]
        local at = seen:at(spot)
        local direct = false
        for _, enemy in ipairs(enemies) do direct = direct or nav.sees(enemy, spot) end
        check(at == direct, "seen:at disagrees with nav.sees")
        check(nav.visible(spot, enemies):at(spot) == direct, "a spot as target disagrees with nav.sees")
        local area = reach.ground:areas()[1]
        check(#nav.visible(area, enemies):spans() > 0, "an area as target gives nothing")
        check(#nav.visible(spans[1], enemies):spans() > 0, "a span as target gives nothing")
        check(#nav.visible({spans[1], spot}, enemies):spans() > 0, "a list as target gives nothing")
        check(nav.spot(spot).area == spot.area and nav.stand(spot).y == spot.y, "nav.spot or nav.stand disagrees with the spot")
    end

    if reach:has_air() then
        t0 = ai.clock_ms()
        local air_spans = reach.air:spans()
        wa.log(string.format("  flight search in %.2f ms", ai.clock_ms() - t0))
        check_set("air", reach.air, reach.ground, worm)
        if #air_spans > 0 then
            wa.log(string.format("  air ground seen by the enemies: %.0f%%", nav.visible(reach.air, enemies):fraction() * 100))
        end
    end

    wa.log(string.format("  self test done, %d problems so far", problems))
end

local checked = false

-- The obstacles stamped into the data must be the game's own: every other worm, and every oil drum.
local function check_obstacles(worm)
    local worms_seen, drums_seen = nav.obstacles("worm"), nav.obstacles("oil_drum")
    local others = 0
    for _, other in ipairs(wa.worms.all()) do
        if other.id ~= worm.id then others = others + 1 end
    end
    check(#worms_seen == others, string.format("%d worms among the obstacles, %d other worms in the game", #worms_seen, others))
    check(#drums_seen == #wa.oil.all(), string.format("%d oil drums among the obstacles, %d in the game", #drums_seen, #wa.oil.all()))
    for _, drum in ipairs(wa.oil.all()) do
        local near, away = nav.obstacle_near(drum, "oil_drum")
        check(near and away == 0, string.format("no oil drum obstacle at the drum at %d,%d", math.floor(drum.x), math.floor(drum.y)))
    end
    local near, away = nav.obstacle_near(worm, "oil_drum")
    wa.log(string.format("SELFTEST obstacles: %d worms, %d oil drums, %d in all; the nearest drum to worm %d is %s", #worms_seen, #drums_seen, #nav.obstacles(), worm.id,
        near and string.format("%d px away at %d,%d", math.floor(away), near.x, near.y) or "none"))
end

-- Aim error must stay within its limits, keep the other fields and leave the shot it was given alone.
local function check_aim_error()
    local shot = { aim = 0.6, power = 0.5, fuse = 3, facing = -1, miss = 4 }
    local most_aim, most_power, fuses = 0, 0, {}
    for _ = 1, 200 do
        local off = ai.apply_aim_error(shot, { aim = 0.05, power = 0.1, fuse = 1 })
        most_aim, most_power = math.max(most_aim, math.abs(off.aim - 0.6)), math.max(most_power, math.abs(off.power - 0.5))
        fuses[off.fuse] = (fuses[off.fuse] or 0) + 1
        check(math.abs(off.aim - 0.6) <= 0.05 and math.abs(off.power - 0.5) <= 0.1 and off.fuse >= 2 and off.fuse <= 4, "aim error over its limit")
        check(off.facing == -1 and off.miss == 4 and math.abs(off.aim_error - (off.aim - 0.6)) < 1e-9, "aim error lost a field")
    end
    local same, edge = ai.apply_aim_error(shot, {}), ai.apply_aim_error({ aim = 0.99, power = 0.99, fuse = 5 }, { aim = 0.5, power = 0.5, fuse = 3 })
    check(same.aim == 0.6 and same.power == 0.5 and same.fuse == 3 and same.aim_error == nil, "aim error with no limits changed the shot")
    check(shot.aim == 0.6 and shot.power == 0.5 and shot.fuse == 3, "aim error changed the shot it was given")
    check(edge.aim <= 1 and edge.power <= 1 and edge.fuse <= 5, "aim error left the game's range")
    wa.log(string.format("SELFTEST aim error: aim off by up to %.3f of 0.05, power %.3f of 0.1, fuse 2/3/4 in %d/%d/%d of 200", most_aim, most_power, fuses[2] or 0, fuses[3] or 0, fuses[4] or 0))
end

-- A rate function must be asked about explosions, decide the pick and come back in the result.
local function check_rate(worm)
    local target = worms.enemies(worm)[1]
    if not target then return end
    for _, weapon in ipairs({ "bazooka", "grenade" }) do
        local plain = ai.shot(worm, target, { weapon = weapon, wind = wa.world.wind() })
        local calls, seen = 0, nil
        -- Explosions to the left of the target are worth more the further left they are, within 60 px.
        local rated = ai.shot(worm, target, { weapon = weapon, wind = wa.world.wind(), rate = function(x, y, flight)
            calls = calls + 1
            seen = seen or (type(flight.miss) == "number" and type(flight.aim) == "number" and flight.expected_miss == flight.miss)
            return math.abs(x - (target.x - 30)) < 60 and math.abs(y - target.y) < 60 and (target.x - x) / 60 or -1
        end })
        check((plain == nil) == (rated == nil), weapon .. ": a rate function changed whether there is a shot")
        if rated then
            check(calls > 0 and seen, weapon .. ": the rate function was not called with a flight")
            check(rated.value ~= nil, weapon .. ": no value in a rated shot")
            check(rated.value < 0 or rated.x <= plain.x + 1, weapon .. ": the rated shot is not the one the rate function likes")
            wa.log(string.format("SELFTEST rate %s: %d calls, plain goes off at %d,%d (miss %.0f), rated at %d,%d (miss %.0f, value %.2f)", weapon, calls, plain.x, plain.y, plain.miss,
                rated.x, rated.y, rated.miss, rated.value))
        end
    end
end

-- The homing calls must agree with each other, and a homing weapon is not fired without a marker.
local function check_homing(worm)
    local target = worms.enemies(worm)[1]
    if not target then return end
    for _, weapon in ipairs({ "homing_missile", "homing_pigeon", "magic_bullet" }) do
        local facts = ai.homing(weapon)
        check(facts and facts.arm_frames > 0 and facts.homing_frames > facts.arm_frames, weapon .. ": no homing facts")
        check(facts.charged == (weapon == "homing_missile") and facts.avoids_land == (weapon ~= "homing_missile"), weapon .. ": wrong homing facts")
        local shot = ai.homing_shot(worm, target, { weapon = weapon })
        if shot then
            check(shot.marker and math.abs(shot.marker.x - target.x) <= 1 and shot.aim >= 0 and shot.aim <= 1 and shot.power > 0 and shot.power <= 1, weapon .. string.format(": homing shot out of range (marker %s, target %.1f, aim %.3f, power %.3f)", tostring(shot.marker and shot.marker.x), target.x, shot.aim, shot.power))
            local seen
            ai.homing_shot(worm, target, { weapon = weapon, rate = function(x, y, flight) seen = seen or flight.expected_miss ~= flight.miss; return -flight.miss end })
            check(seen == false, weapon .. ": the rate function got an expected miss that is not the miss")
            local path = ai.homing_path(worm, { weapon = weapon, marker = shot.marker, aim = shot.aim, power = shot.power, facing = shot.facing })
            local last = path and path[#path]
            check(last and #path >= shot.frames and math.abs(last.x - shot.x) <= 2 and math.abs(last.y - shot.y) <= 2, weapon .. ": homing path does not end where the shot does")
            wa.log(string.format("SELFTEST homing %s: miss %.0f in %d frames, homed %s", weapon, shot.miss, shot.frames, tostring(shot.homed)))
        else
            wa.log("SELFTEST homing " .. weapon .. ": no shot")
        end
    end
    local ok, why = ai.can_use(worm, "bazooka")
    check(ok or why, "can_use gave nothing")
end

local function nearest_enemy(worm)
    local best, best_d
    for _, enemy in ipairs(worms.enemies(worm)) do
        local d = math.abs(enemy.x - worm.x) + math.abs(enemy.y - worm.y)
        if not best or d < best_d then best, best_d = enemy, d end
    end
    return best
end

-- The rough solves must give a usable shot, marked rough, in less time than the full one.
local function check_fast(worm)
    local target = nearest_enemy(worm)
    if not target then return end
    for _, weapon in ipairs({ "bazooka", "grenade", "homing_missile", "magic_bullet" }) do
        local solve = (weapon == "bazooka" or weapon == "grenade") and ai.shot or ai.homing_shot
        local line = "SELFTEST fast " .. weapon .. ":"
        for _, mode in ipairs({ false, true, "guess" }) do
            local asked = 0
            local started = ai.clock_ms()
            local shot = solve(worm, target, { weapon = weapon, wind = wa.world.wind(), fast = mode, rate = function(x, y, flight) asked = asked + 1; return -flight.miss end })
            local took = ai.clock_ms() - started
            if shot then
                check((shot.rough == true) == (mode ~= false), weapon .. ": rough flag wrong for fast = " .. tostring(mode))
                check(mode == false or asked == 0, weapon .. ": a rough solve asked the rate function")
                check(mode == false or (shot.aim > 0 and shot.aim <= 1 and shot.power > 0 and shot.power <= 1 and shot.frames > 0), weapon .. ": rough shot out of range")
                check(mode == false or solve ~= ai.shot or shot.expected_miss == shot.miss, weapon .. ": rough shot's expected miss is not its miss")
            end
            line = line .. string.format(" %s %s in %.1f ms;", mode == false and "full" or mode == true and "fast" or "guess", shot and string.format("miss %.0f", shot.miss) or "no shot", took)
        end
        wa.log(line)
    end
end

function M.on_turn(worm)
    checked = false
end

function M.on_frame(worm)
    -- The navigation data lags the land by a frame or two, so wait until it is current.
    if checked or not nav.ready() then return end
    checked = true
    M.run(worm)
    check_obstacles(worm)
    check_aim_error()
    check_rate(worm)
    check_homing(worm)
    check_fast(worm)
end

return M
