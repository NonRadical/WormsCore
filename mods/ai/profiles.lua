-- How a worm thinks: how well it aims, and what it takes into account when it picks where a shot should go off.
-- A profile is { name, aim_error, traits, rate_shot }; M.of(worm) says which one a worm has.
-- rate_shot(ctx) gives the function ai.shot is handed as `rate`: it is asked about the place a shot is meant to go off, not about where a badly aimed one ends up.
-- ctx: from, target, allies (lists of positions), hurts_within and keep_clear (the weapon's, in pixels).

local M = {}

M.drum_reach = 50 -- Pixels from an explosion within which an oil drum goes up too.

local function near(x, y, p, within)
    local dx, dy = p.x - x, p.y - y
    return math.max(0, 1 - math.sqrt(dx * dx + dy * dy) / within)
end

-- Makes a rate_shot from traits:
--   foresight 0 to 1: how much of the miss to expect under its own aim error it counts on top of the perfect shot's miss.
--   friendly_fire: how much an explosion by itself or a team mate counts against one by the target (0 = does not care).
--   drums: it sees the oil drums a blast would set off, and counts their blast as part of the shot's.
function M.rater(traits)
    return function(ctx)
        local drums = traits.drums and wa.oil.all() or {}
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
profile("dim", { aim = 0.04, power = 0.1, fuse = 1 }, { foresight = 0, friendly_fire = 0, drums = false, solver = "fast" })

M.order = { "sharp", "average", "dim" }

-- The profile of a worm: every worm is sharp unless the command line says otherwise.
-- "wkprofile=<name>" gives all worms that one; "wkai=brain-error" makes them average, "wkai=brain-dim" dim; "wkai=brain-mixed" hands the three out by the worm's place in its team.
function M.of(worm)
    local forced = ai.arg("wkprofile")
    if forced and M[forced] and M[forced].rate_shot then return M[forced] end
    if ai.arg("wkai") == "brain-error" then return M.average end
    if ai.arg("wkai") == "brain-dim" then return M.dim end
    if ai.arg("wkai") == "brain-mixed" then return M[M.order[worm.id % 16 % 3 + 1]] end
    return M.sharp
end

return M
