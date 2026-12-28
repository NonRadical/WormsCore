-- Ally test: each turn a team mate is put right by the worm with the turn and the brain then plays with the blow torch and the drill only,
-- to see that neither is used into or beside the team mate.
-- The cases go round: the team mate in front (toward the nearest enemy), behind, further ahead (where a dig that stops short of it may still burn it).
-- Lines start with ALLY; PASS = the team mate lost no health over the turn.

local worms = require("worms")
local scoring = require("scoring")
local brain = require("brain")

local M = {}

M.settle = 100 -- Frames from the warp until the brain takes the turn.
M.beside = 16  -- Pixels across from the worm the team mate is put.
-- "wkai=allyshot" is the same with the team mate overlapping the worm and the brain free to shoot.
if ai.arg("wkai") == "allyshot" then M.beside = 6 end
M.ahead = 55   -- Pixels across for the case further ahead.
M.cases = { "in front", "behind", "ahead" }

local turn, frame, ally, case, before, last = 0, 0, nil, nil, nil, nil

local function nearest(list, to)
    local best
    for _, worm in ipairs(list) do
        if not best or scoring.distance(worm, to) < scoring.distance(best, to) then best = worm end
    end
    return best
end

-- The turn before is judged when the next one starts, once everything has come to rest.
local function judge()
    if not last then return end
    local now
    for _, worm in ipairs(wa.worms.all()) do
        if worm.id == last.id then now = worm.hp end
    end
    wa.log(string.format("ALLY %s: turn %d, team mate %d %s, health %d -> %s", now == last.hp and "PASS" or "FAIL", last.turn, last.id, last.case, last.hp, tostring(now)))
    last = nil
end

function M.on_turn(worm)
    judge()
    turn = turn + 1
    frame, ally, before = 0, nil, nil
    case = (turn - 1) % #M.cases + 1
end

function M.on_frame(worm)
    frame = frame + 1
    if frame == 40 then
        ally = nearest(worms.allies(worm), worm)
        local enemy = nearest(worms.enemies(worm), worm)
        if not ally or not enemy then
            wa.log(string.format("ALLY turn %d: no team mate or no enemy", turn))
            ally = nil
            return
        end
        local toward = enemy.x < worm.x and -1 or 1
        local side = M.cases[case] == "behind" and -toward or toward
        local across = M.cases[case] == "ahead" and M.ahead or M.beside
        local ok = ally:warp({ x = worm.x + side * across, y = worm.y - 6, vx = 0, vy = 0 })
        wa.log(string.format("ALLY turn %d: worm %d at %.0f,%.0f, enemy %d at %.0f,%.0f, team mate %d put %s at %.0f,%.0f: %s", turn, worm.id, worm.x, worm.y, enemy.id, enemy.x,
            enemy.y, ally.id, M.cases[case], worm.x + side * across, worm.y - 6, tostring(ok)))
        return
    end
    if frame < 40 + M.settle then return end
    if frame == 40 + M.settle then
        if ally then
            last = { id = ally.id, hp = ally.hp, turn = turn, case = M.cases[case] }
            wa.log(string.format("ALLY turn %d START: worm %d at %.0f,%.0f, team mate %d at %.0f,%.0f, health %d", turn, worm.id, worm.x, worm.y, ally.id, ally.x, ally.y, ally.hp))
        end
        brain.on_turn(worm)
    end
    brain.on_frame(worm)
end

return M
