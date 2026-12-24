-- How good a spot is to stand on at the end of a turn, from 0 to 1.

local M = {}

M.far_enough = 250     -- Pixels from the nearest enemy past which more distance adds nothing.
M.distance_share = 0.25 -- What being far_enough from every enemy is worth; the rest, the larger part, is for a spot no enemy has a straight line to.
M.blast_radius = 110   -- Pixels from a dynamite that count as in its blast.

function M.clamp(value)
    return math.max(0, math.min(1, value))
end

local function distance(a, b)
    local dx, dy = a.x - b.x, a.y - b.y
    return math.sqrt(dx * dx + dy * dy)
end
M.distance = distance

function M.spot(spot, enemies)
    local nearest, seen = M.far_enough, false
    for _, enemy in ipairs(enemies) do
        nearest = math.min(nearest, distance(spot, enemy))
        seen = seen or nav.sees(enemy, spot)
    end
    return nearest / M.far_enough * M.distance_share + (seen and 0 or 1 - M.distance_share)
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
