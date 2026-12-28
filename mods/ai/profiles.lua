-- How a worm thinks: how well it aims, and what it takes into account when it picks where a shot should go off.
-- A profile is { name, aim_error, traits, rate_shot }; M.of(worm) says which one a worm has.
-- rate_shot(ctx) gives the function ai.shot is handed as `rate`: it is asked about the place a shot is meant to go off, not about where a badly aimed one ends up.
-- ctx: from, target, allies (lists of positions), hurts_within and keep_clear (the weapon's, in pixels).

local scoring = require("scoring")

local M = {}

M.drum_reach = 50 -- Pixels from an explosion within which an oil drum or a mine goes up too.

local function near(x, y, p, within)
    local dx, dy = p.x - x, p.y - y
    return math.max(0, 1 - math.sqrt(dx * dx + dy * dy) / within)
end

-- Makes a rate_shot from traits:
--   foresight 0 to 1: how much of the miss to expect under its own aim error it counts on top of the perfect shot's miss.
--   friendly_fire: how much an explosion by itself or a team mate counts against one by the target (0 = does not care).
--   drums: it sees the oil drums and mines a blast would set off, and counts their blast as part of the shot's.
function M.rater(traits)
    return function(ctx)
        local drums = traits.drums and scoring.explosives() or {}
        local function harm(x, y)
            local worst = near(x, y, ctx.from, ctx.keep_clear)
            for _, ally in ipairs(ctx.allies) do worst = math.max(worst, near(x, y, ally, ctx.keep_clear)) end
            return worst
        end
        return function(x, y, shot)
            local miss = shot.miss + traits.foresight * (shot.expected_miss - shot.miss)
            local value = math.max(-1, 1 - miss / ctx.hurts_within)
            if traits.friendly_fire > 0 then
                local worst = harm(x, y)
                for _, drum in ipairs(drums) do
                    if near(x, y, drum, M.drum_reach) > 0 then worst = math.max(worst, harm(drum.x, drum.y)) end
                end
                value = value - traits.friendly_fire * worst
            end
            return value
        end
    end
end

local function profile(name, aim_error, traits)
    M[name] = { name = name, aim_error = aim_error, traits = traits, rate_shot = M.rater(traits) }
end

profile("sharp", nil, { foresight = 1, friendly_fire = 1, drums = true })
profile("average", { aim = 0.02, power = 0.05, fuse = 1 }, { foresight = 1, friendly_fire = 1, drums = false })
-- solver: nil for the full solve, "fast" for a few flights on a coarse grid, "guess" for one flight of a guess that ignores land and wind.
-- flying: how well it handles the jet pack; nil flies as well as the pilot can.
--   speed: share of the pilot's cruise speed, so the flight burns more fuel than its plan counts.
--   fuel_hope: on `chance` percent of its turns it plans as if it had up to `most` percent more fuel than it has.
--   steady_speed, steady_frames: sideways speed it calls hovering and the longest it waits for that before a drop; dynamite keeps the worm's speed.
--   drop_off: pixels to either side its drop point may sit from over the target.
--   blast_care: share of the blast radius its retreat spot keeps from the target.
profile("dim", { aim = 0.04, power = 0.1, fuse = 1 }, { foresight = 0, friendly_fire = 0, drums = false, solver = "fast",
    flying = { speed = 0.65, fuel_hope = { chance = 50, most = 40 }, steady_speed = 0.6, steady_frames = 25, drop_off = 22, blast_care = 0.5 } })

-- What a turn's flights go by, drawn once a turn: speed, fuel_scale, steady_speed, steady_frames (nil = the action's own), drop_off (pixels, signed), blast_care.
function M.flying(turn)
    if turn.flying then return turn.flying end
    local skill = M.mind(turn, "agi").traits.flying
    local flying = { speed = 1, fuel_scale = 1, drop_off = 0, blast_care = 1 }
    if skill then
        flying.speed = skill.speed or 1
        flying.steady_speed, flying.steady_frames = skill.steady_speed, skill.steady_frames
        flying.blast_care = skill.blast_care or 1
        if skill.drop_off then flying.drop_off = wa.random(-skill.drop_off, skill.drop_off) end
        local hope = skill.fuel_hope
        if hope and wa.random(1, 100) <= hope.chance then flying.fuel_scale = 1 + wa.random(1, hope.most) / 100 end
    end
    turn.flying = flying
    return flying
end

M.order = { "sharp", "average", "dim" }

-- The profile of a worm for one skill ("int", the default, or "agi"): sharp unless the command line or its stats say otherwise.
-- A worm with stats (ai.stats, from its team's roster) thinks at its best on that stat's share of its turns and is dim on the others.
-- "wkprofile=<name>" gives all worms that one; "wkai=brain-error" makes them average, "wkai=brain-dim" dim, "wkai=brain-sharp" sharp whatever their stats; "wkai=brain-mixed" hands the three out by the worm's place in its team.
function M.of(worm, skill)
    local forced = ai.arg("wkprofile")
    if forced and M[forced] and M[forced].rate_shot then return M[forced] end
    if ai.arg("wkai") == "brain-error" then return M.average end
    if ai.arg("wkai") == "brain-dim" or ai.arg("wkai") == "bomb-dim" then return M.dim end
    if ai.arg("wkai") == "brain-sharp" then return M.sharp end
    -- One team dim against one sharp: "dim-vs-sharp" makes team 1 the dim one, "sharp-vs-dim" team 2.
    local dim_team = ai.arg("wkai") == "dim-vs-sharp" and 1 or ai.arg("wkai") == "sharp-vs-dim" and 2 or nil
    if dim_team then return math.floor(worm.id / 16) == dim_team and M.dim or M.sharp end
    if ai.arg("wkai") == "brain-mixed" then return M[M.order[worm.id % 16 % 3 + 1]] end
    local stats = ai.stats(worm)
    if stats then return wa.random(1, 100) <= stats[skill or "int"] and M.sharp or M.dim end
    return M.sharp
end

-- The profile a turn uses for a skill: turn.profile for "int", turn.agile for "agi" (throws, melee, the jet pack).
function M.mind(turn, skill)
    return skill == "agi" and turn.agile or turn.profile or M.sharp
end

return M
