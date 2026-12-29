-- How good a spot is to stand on at the end of a turn, from 0 to 1.

local M = {}

M.far_enough = 250     -- Pixels from the nearest enemy past which more distance adds nothing.
M.distance_share = 0.25 -- What being far_enough from every enemy is worth; the rest, the larger part, is for a spot no enemy has a straight line to.
M.blast_radius = 152   -- Pixels from a dynamite that cost health: 2 * (damage + 2), damage 75.
M.drum_risk = 60       -- Pixels from an oil drum or a mine within which a spot is risky: one hit on it burns or blasts whoever stands there.
M.drum_penalty = 0.5   -- Share of its score a spot right beside one loses; less the further off, nothing at drum_risk.
M.ledge_look = 90      -- Columns of walking within which a ledge that hurts or drowns is looked for.
M.ledge_risk = 60      -- Pixels from such a ledge within which a spot is risky: a blast or a push sends the worm over it.
M.ledge_penalty = 0.8  -- Share of its score a spot right at one loses.
M.ledge_slope = 0.6    -- Share of the distance that stops counting on ground as steep as 45 degrees down to the ledge: a worm slides there.
M.ledge_fall = 0.8     -- What a fall that hurts counts against one into the water.
M.ledge_all = 0.5      -- With every spot at least this risky, the one furthest from a ledge is taken whatever else it is worth.
M.crowd_risk = 100     -- Pixels from a team mate within which a spot is risky: one blast (a bazooka's reaches 104 px) hurts both.
M.crowd_penalty = 0.6  -- Share of its score a spot right beside a team mate loses; less the further off, nothing at crowd_risk.
M.mates = {}           -- The other worms of the team of the worm with the turn (brain.lua sets it when it plans).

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

-- The pixels round a blast that cost health, and what it takes at a place: the game's rule, radius 2 * (damage + 2).
function M.reach_of(damage) return 2 * (damage + 2) end

function M.blast(damage, at, pos)
    local radius = M.reach_of(damage)
    local d = distance(at, pos)
    return d < radius and math.floor(damage * (radius - d) / radius) or 0
end

-- How much a ledge threatens a spot, 0 to 1: the edge of a fall that hurts or of a drop into the water, nearer on ground that slopes down to it.
function M.ledge_danger(spot)
    local worst = 0
    for _, ledge in ipairs(nav.ledge_near(spot, M.ledge_look)) do
        local steep = ledge.descent > 0 and math.min(1, ledge.descent / math.max(ledge.distance, 1)) or 0
        local away = ledge.distance * (1 - M.ledge_slope * steep)
        local danger = M.clamp(1 - away / M.ledge_risk) * (ledge.kind == "water" and 1 or M.ledge_fall)
        if danger > worst then worst = danger end
    end
    return worst
end

-- How much standing by a team mate threatens a spot: 1 on top of one, 0 at crowd_risk pixels or with none about.
function M.crowd_danger(spot)
    local worst = 0
    for _, mate in ipairs(M.mates) do
        if mate.hp > 0 then worst = math.max(worst, 1 - distance(spot, mate) / M.crowd_risk) end
    end
    return M.clamp(worst)
end

-- The worst of what threatens a spot whatever the enemies do: a ledge, a drum or mine, a team mate close by.
function M.danger(spot)
    return math.max(M.ledge_danger(spot), M.drum_danger(spot), M.crowd_danger(spot))
end

function M.spot(spot, enemies)
    local nearest, seen = M.far_enough, false
    for _, enemy in ipairs(enemies) do
        nearest = math.min(nearest, distance(spot, enemy))
        seen = seen or nav.sees(enemy, spot)
    end
    local score = nearest / M.far_enough * M.distance_share + (seen and 0 or 1 - M.distance_share)
    local danger = M.ledge_danger(spot)
    return score * (1 - M.drum_penalty * M.drum_danger(spot)) * (1 - M.crowd_penalty * M.crowd_danger(spot)) * (1 - M.ledge_penalty * danger), danger
end

-- The best spot of a list, with its score; `allow(spot)` (optional) leaves spots out.
function M.best(spots, enemies, allow)
    local best, top, safest, least, least_score
    for _, spot in ipairs(spots) do
        if not allow or allow(spot) then
            local score, danger = M.spot(spot, enemies)
            if not top or score > top then best, top = spot, score end
            if not least or danger < least then safest, least, least_score = spot, danger, score end
        end
    end
    -- Nowhere away from a dangerous ledge: as far from one as the worm can get.
    if least and least >= M.ledge_all then return safest, least_score end
    return best, top
end

return M
