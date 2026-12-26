-- Telemetry: lines starting with TELEMETRY in the log, which tools/telemetry.py turns into match history and figures.
-- "match" once, "turn" when a turn's plan is over, "use" for each weapon used, "after" at the next turn's start with what the turn did to the worms' health, "death" for each worm that dies.
-- Nothing here writes to the game.

local M = {}

M.jump = 40 -- A move of more than this in one frame is a teleport or a warp, not distance travelled.

local current, before, crates_before

local function say(text) wa.log("TELEMETRY " .. text) end

-- Health and team of every worm alive.
local function snapshot()
    local list = {}
    for _, worm in ipairs(wa.worms.all()) do list[worm.id] = { hp = worm.hp or 0, team = worm.team } end
    return list
end

-- What the turn before did to the worms, seen from the worm that had it.
local function after(now)
    local hit = { enemy = 0, ally = 0, self = 0 }
    local kills, lost, healed = 0, 0, 0
    for _, id in ipairs(wa.sorted(before)) do
        local was, is = before[id], now[id]
        local drop = was.hp - (is and is.hp or 0)
        local side = id == current.id and "self" or was.team == current.team and "ally" or "enemy"
        if drop > 0 then hit[side] = hit[side] + drop end
        if drop < 0 and side == "self" then healed = -drop end
        if not is or is.hp <= 0 then
            if side == "enemy" then kills = kills + 1 else lost = lost + 1 end
        end
    end
    say(string.format("after turn=%d enemy_damage=%d ally_damage=%d self_damage=%d kills=%d lost=%d healed=%d crates=%d", current.number, hit.enemy, hit.ally, hit.self, kills, lost, healed,
        math.max(0, crates_before - #wa.crates.all())))
end

-- Health and worms left per team.
local function teams(now)
    local sums, parts = {}, {}
    for _, id in ipairs(wa.sorted(now)) do
        local team = now[id].team
        sums[team] = sums[team] or { hp = 0, worms = 0 }
        sums[team].hp, sums[team].worms = sums[team].hp + now[id].hp, sums[team].worms + 1
    end
    for _, team in ipairs(wa.sorted(sums)) do parts[#parts + 1] = string.format("%s:%d:%d", tostring(team), sums[team].worms, sums[team].hp) end
    return table.concat(parts, ",")
end

function M.turn_start(worm, number)
    local now = snapshot()
    if current then after(now)
    else
        local size = wa.world.size()
        say(string.format("match ai=%s map=%dx%d wind=%.3f", tostring(ai.arg("wkai") or "brain"), size.w, size.h, wa.world.wind()))
    end
    say(string.format("start turn=%d worm=%d team=%s hp=%d teams=%s", number, worm.id, tostring(worm.team), worm.hp or 0, teams(now)))
    current = { number = number, id = worm.id, team = worm.team, x = worm.x, y = worm.y, from = { x = worm.x, y = worm.y }, travelled = 0, frames = 0, states = {} }
    before, crates_before = now, #wa.crates.all()
end

function M.frame(worm)
    if not current or worm.id ~= current.id then return end
    local dx, dy = worm.x - current.x, worm.y - current.y
    local step = math.sqrt(dx * dx + dy * dy)
    if step <= M.jump then current.travelled = current.travelled + step end
    current.x, current.y, current.frames = worm.x, worm.y, current.frames + 1
    local state = worm.state
    if ai.is_digging and ai.is_digging(worm) then state = "torching" end
    if state and not current.states[state] then
        current.states[state] = true
        -- The jet pack and the parachute are started by the move itself, so they are seen by the worm's state.
        local weapon = ({ jetpacking = "jet_pack", parachuting = "parachute" })[state]
        if weapon then M.used(weapon) end
    end
end

function M.used(weapon)
    if current then say(string.format("use turn=%d weapon=%s", current.number, tostring(weapon))) end
end

-- outcome is PASS, FAIL or IDLE; action the name of what was chosen, nil for none.
function M.turn_end(outcome, action, walked)
    if not current or current.ended then return end
    current.ended = true
    local dx, dy = current.x - current.from.x, current.y - current.from.y
    say(string.format("turn turn=%d worm=%d team=%s outcome=%s action=%s walked=%d travelled=%d net=%d frames=%d", current.number, current.id, tostring(current.team), outcome, tostring(action or "none"),
        walked and 1 or 0, math.floor(current.travelled), math.floor(math.sqrt(dx * dx + dy * dy)), current.frames))
end

-- Every weapon use goes through these two, so they are counted here.
local use, teleport = ai.use, ai.teleport
ai.use = function(worm, weapon, ...)
    local ok, why = use(worm, weapon, ...)
    if ok then M.used(weapon) end
    return ok, why
end
ai.teleport = function(worm, ...)
    local ok, why = teleport(worm, ...)
    if ok then M.used("teleport") end
    return ok, why
end

wa.on.death(function(event)
    local victim = event and event.victim
    if victim then say(string.format("death worm=%d team=%s turn=%d", victim.id, tostring(victim.team), current and current.number or 0)) end
end)

return M
