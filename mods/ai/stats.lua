-- What a worm's stats do to its body, for every worm in the match, players' too: strength gives health and holds it in place when hit.
-- Stats come from the worm's entry in its team folder's roster: "stats": { "int": 0-100, "str": 0-100, "agi": 0-100 } (ai.stats).
-- Intelligence and agility are about how a computer worm plays: see profiles.lua and nav.reach.

local M = {}

M.health_bonus = 0.5 -- Share of the starting health a worm with 100 strength gets on top.
M.knock_resist = 0.5 -- Share of a hit's throw a worm with 100 strength shrugs off.

local strengthened = false
local before = {}

-- Starting health: once, at the first turn of the match.
wa.on.turn_start(function()
    if strengthened then return end
    strengthened = true
    for _, worm in ipairs(wa.worms.all()) do
        local stats = ai.stats(worm)
        local more = stats and math.floor(worm.hp * M.health_bonus * stats.str / 100) or 0
        if more > 0 then
            worm:heal(more)
            wa.log(string.format("STATS worm %d: str %d, health %d", worm.id, stats.str, worm.hp))
        end
    end
end)

-- Knockback: the speed a blast or hit gives the worm is cut by its resistance.
wa.on.hurt(function(hit)
    if hit.kind ~= "blast" and hit.kind ~= "hit" then return end
    local worm = hit.worm
    if hit.phase == "pre" then
        before[worm.id] = { vx = worm.vx, vy = worm.vy }
        return
    end
    local was = before[worm.id]
    before[worm.id] = nil
    local stats = was and ai.stats(worm)
    if not stats or stats.str <= 0 then return end
    local keep = 1 - M.knock_resist * stats.str / 100
    local vx, vy = worm.vx, worm.vy
    if vx == was.vx and vy == was.vy then return end
    worm.vx = was.vx + (vx - was.vx) * keep
    worm.vy = was.vy + (vy - was.vy) * keep
    wa.log(string.format("STATS worm %d: str %d, thrown at %.2f,%.2f in place of %.2f,%.2f", worm.id, stats.str, worm.vx, worm.vy, vx, vy))
end)

return M
