-- How good a spot is to stand on at the end of a turn, from 0 to 1.

local M = {}

M.far_enough = 250     -- Pixels from the nearest enemy past which more distance adds nothing.
M.distance_share = 0.25 -- What being far_enough from every enemy is worth; the rest, the larger part, is for a spot no enemy has a straight line to.
M.blast_radius = 152   -- Pixels from a dynamite that cost health: 2 * (damage + 2), damage 75.
M.drum_risk = 60       -- Pixels from an oil drum or a mine within which a spot is risky: one hit on it burns or blasts whoever stands there.
M.drum_penalty = 0.5   -- Share of its score a spot right beside one loses; less the further off, nothing at drum_risk.

function M.clamp(value)
    return math.max(0, math.min(1, value))
end

local function distance(a, b)
    local dx, dy = a.x - b.x, a.y - b.y
    return math.sqrt(dx * dx + dy * dy)
end
M.distance = distance

-- The oil drums and mines of the map, as positions; listed once a frame (brain.lua calls M.fresh).
function M.explosives()
    if M.listed then return M.listed end
    local list = {}
    for _, drum in ipairs(wa.oil.all()) do list[#list + 1] = { x = drum.x, y = drum.y, kind = "drum" } end
    for _, mine in ipairs(wa.mines.all()) do list[#list + 1] = { x = mine.x, y = mine.y, kind = "mine" } end
    M.listed = list
    return list
end

function M.fresh()
    M.listed = nil
end

-- The nearest oil drum or mine within some pixels of a position, and how far it is.
function M.explosive_near(pos, within)
    local best, away
    for _, thing in ipairs(M.explosives()) do
        local d = distance(thing, pos)
        if d <= within and (not away or d < away) then best, away = thing, d end
    end
    return best, away
end

-- How much an oil drum or a mine threatens a spot: 1 right beside one, 0 at drum_risk pixels or with none about.
function M.drum_danger(spot)
    local thing, away = M.explosive_near(spot, M.drum_risk)
    return thing and 1 - away / M.drum_risk or 0
end

function M.spot(spot, enemies)
    local nearest, seen = M.far_enough, false
    for _, enemy in ipairs(enemies) do
        nearest = math.min(nearest, distance(spot, enemy))
        seen = seen or nav.sees(enemy, spot)
    end
    local score = nearest / M.far_enough * M.distance_share + (seen and 0 or 1 - M.distance_share)
    return score * (1 - M.drum_penalty * M.drum_danger(spot))
end

-- The best spot of a list, with its score; `allow(spot)` (optional) leaves spots out.
function M.best(spots, enemies, allow)
    local best, top
    for _, spot in ipairs(spots) do
        if not allow or allow(spot) then
            local score = M.spot(spot, enemies)
            if not top or score > top then best, top = spot, score end
        end
    end
    return best, top
end

return M
