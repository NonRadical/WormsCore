-- Move test: each turn the worm goes to the spot of its reach that takes longest to get to, then skips its go.
-- Two turns use the ground set, then two the air set (so each team gets both); in flight it drops dynamite when an enemy is below.
-- Every third turn is a bombing run: a flight over the nearest enemy, dynamite let go there, and on to the spot furthest from it that the retreat time allows.
-- A ground turn first looks for a jump to test: a spot whose route has a link of the jump kind tested least so far (jump, high_jump, backflip), nearest first.
-- "MOVETEST JUMP PASS" means the move got there without planning again, so every link landed where the plan said.
-- One line starting with MOVETEST per move goes to the log.

local worms = require("worms")

local M = {}

local turn = 0
local active
local move, wait, asked, dropped, refused, bombing

local jump_kinds = { "jump", "high_jump", "backflip" }
local jumps = { jump = { tried = 0, passed = 0 }, high_jump = { tried = 0, passed = 0 }, backflip = { tried = 0, passed = 0 } }
local testing -- The jump kind this turn's move tests, with its link.

-- The nearest spot whose route uses a link of the kind, with that link.
local function with_link(reach, kind)
    local best, link
    for _, spot in ipairs(reach.ground:spots(8)) do
        if not best or spot.frames < best.frames then
            for _, step in ipairs(reach.ground:route(spot) or {}) do
                if step.kind == kind then
                    best, link = spot, step
                    break
                end
            end
        end
    end
    return best, link
end

-- Starts a move that tests a jump kind, the least tested one the worm has a link for; false when it has none.
local function test_jump(worm, reach)
    local order = {}
    for _, kind in ipairs(jump_kinds) do order[#order + 1] = kind end
    table.sort(order, function(a, b) return jumps[a].tried < jumps[b].tried end)
    for _, kind in ipairs(order) do
        local spot, link = with_link(reach, kind)
        if spot then
            testing = { kind = kind, link = link }
            jumps[kind].tried = jumps[kind].tried + 1
            wa.log(string.format("MOVETEST start: turn %d, jump test %s, link %d,%d -> %d,%d, from %d,%d to %d,%d (%d frames expected)", turn, kind, link.from.x, link.from.y,
                link.to.x, link.to.y, math.floor(worm.x), math.floor(worm.y), spot.x, spot.y, spot.frames))
            return spot
        end
    end
    wa.log("MOVETEST turn " .. turn .. ": no jump link within reach to test")
end

local function below(worm)
    for _, enemy in ipairs(worms.enemies(worm)) do
        if math.abs(enemy.x - worm.x) < 20 and enemy.y > worm.y + 30 and nav.sees(worm, enemy) then return enemy end
    end
end

local function finished(m)
    local worm = active
    local status = ai.turn_status()
    wa.log(string.format("MOVETEST %s: %s%s; turn %d, worm at %d,%d, target %d,%d, %d frames, fuel %.2f%s, %.2f s left%s",
        m.status == "done" and "PASS" or "FAIL", m.status, m.reason and (" (" .. m.reason .. ")") or "", turn,
        worm and math.floor(worm.x) or -1, worm and math.floor(worm.y) or -1, m.target.x, m.target.y, m.frames, m.fuel_used,
        dropped and ", dynamite dropped" or "", status:time_remaining() or -1, status:is_in_retreat_time() and " of retreat" or ""))
    if testing then
        local ok = m.status == "done" and m.replans == 0
        local count = jumps[testing.kind]
        if ok then count.passed = count.passed + 1 end
        wa.log(string.format("MOVETEST JUMP %s: %s %d,%d -> %d,%d; %s; so far jump %d/%d, high_jump %d/%d, backflip %d/%d", ok and "PASS" or "FAIL", testing.kind,
            testing.link.from.x, testing.link.from.y, testing.link.to.x, testing.link.to.y,
            ok and "landed as planned" or m.status ~= "done" and ("the move " .. m.status) or ("planned again " .. m.replans .. " times"),
            jumps.jump.passed, jumps.jump.tried, jumps.high_jump.passed, jumps.high_jump.tried, jumps.backflip.passed, jumps.backflip.tried))
        testing = nil
    end
    wait = 50
end

function M.on_turn(worm)
    active = worm
    turn = turn + 1
    move, asked, dropped, refused, bombing, testing = nil, false, false, false, false, nil
    wait = 100
end

-- Plans the bombing run and starts it; false when there is none to fly.
local function bomb(worm)
    local target
    for _, enemy in ipairs(worms.enemies(worm)) do
        if not target or math.abs(enemy.x - worm.x) < math.abs(target.x - worm.x) then target = enemy end
    end
    if not target then return false end
    local reach, best, far
    for _, up in ipairs({ 40, 60, 90, 130 }) do
        reach = nav.reach(worm, { drop_at = { x = math.floor(target.x), y = math.floor(target.y) - up } })
        if reach.drop then break end
    end
    if not reach.drop then
        wa.log("MOVETEST SKIP: turn " .. turn .. ", no flight over the enemy at " .. math.floor(target.x) .. "," .. math.floor(target.y) .. " (" .. tostring(reach.drop_problem) .. ")")
        return false
    end
    for _, spot in ipairs(reach.air:spots(8)) do
        local away = math.abs(spot.x - target.x) + math.abs(spot.y - target.y)
        if not far or away > far then best, far = spot, away end
    end
    if not best then
        wa.log("MOVETEST SKIP: turn " .. turn .. ", nowhere to retreat to after a drop at " .. reach.drop.x .. "," .. reach.drop.y)
        return false
    end
    wa.log(string.format("MOVETEST start: turn %d, bombing run, from %d,%d over %d,%d (%d frames, fuel %.2f) to %d,%d (%d frames in all, retreat %d frames, %d from the enemy)",
        turn, math.floor(worm.x), math.floor(worm.y), reach.drop.x, reach.drop.y, reach.drop.frames, reach.drop.fuel, best.x, best.y, best.frames, reach.drop.retreat_frames, math.floor(far)))
    bombing = true
    move = reach.air:move_to(best, { on_done = finished, free_jetpack = worm:ammo("jet_pack") == 0 })
    return true
end

local idle = false -- Nothing to do this turn: the go is skipped instead of sitting the clock out.

function M.on_frame(worm)
    if wait and wait > 0 then
        wait = wait - 1
        return
    end
    if not asked then
        if not nav.ready() then return end
        asked = true
        if turn % 3 == 0 and bomb(worm) then return end
        local reach = nav.reach(worm)
        -- Two turns by ground, then two by air, so that both teams (which take turns) get both; a set with nothing in it gives way to the other.
        local air = math.floor((turn - 1) / 2) % 2 == 1
        local best = not air and test_jump(worm, reach) or nil
        local started = best ~= nil
        for try = 1, 2 do
            if best then break end
            for _, spot in ipairs((air and reach.air or reach.ground):spots(8)) do
                if not best or spot.frames > best.frames then best = spot end
            end
            if best then break end
            if try == 1 then
                wa.log("MOVETEST turn " .. turn .. ": nothing to go to by " .. (air and "air" or "ground") .. ", trying the other way")
                air = not air
            end
        end
        local set = air and reach.air or reach.ground
        if not best then
            wa.log("MOVETEST SKIP: turn " .. turn .. ", nothing to go to")
            wait = 50
            idle = true
            return
        end
        if not started then
            wa.log(string.format("MOVETEST start: turn %d, %s, from %d,%d to %d,%d (%d frames expected), jet packs %d",
                turn, air and "air" or "ground", math.floor(worm.x), math.floor(worm.y), best.x, best.y, best.frames, worm:ammo("jet_pack")))
        end
        move = set:move_to(best, { on_done = finished, free_jetpack = air and worm:ammo("jet_pack") == 0 })
        return
    end
    if move and move.running then
        if worm.state == "jetpacking" then
            if not refused then
                -- The flying rule: a bazooka must be turned down.
                local ok, why = ai.use(worm, "bazooka")
                wa.log("MOVETEST bazooka in flight: " .. tostring(ok) .. " " .. tostring(why))
                refused = true
                -- The time rule: a drop is turned down while the rest of the move would not fit in the retreat time.
                local can, no = ai.can_use(worm, "dynamite")
                wa.log(string.format("MOVETEST dynamite now: %s %s, %d frames left, retreat %.0f s", tostring(can), tostring(no), move.frames_left, ai.turn_status():retreat_time() or -1))
            end
            -- On a bombing run at the planned point; otherwise when an enemy happens to be below and the rest of the move fits in the retreat time.
            local now = bombing and move.at_drop or (not bombing and below(worm))
            if not dropped and now then
                local ok, why = ai.use(worm, "dynamite")
                wa.log(string.format("MOVETEST dynamite: %s %s at %d,%d, %d frames left, retreat %.0f s", tostring(ok), tostring(why), math.floor(worm.x), math.floor(worm.y),
                    move.frames_left, ai.turn_status():retreat_time() or -1))
                dropped = true
            end
        end
        return
    end
    -- The move is over, or there was none: end the turn.
    if move or idle then
        move, idle = nil, false
        local ok, why = ai.use(worm, "skip_go")
        wa.log("MOVETEST skip go: " .. tostring(ok) .. " " .. tostring(why))
    end
end

return M
