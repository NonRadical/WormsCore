-- The worm's turn as a state machine: await_ready, planning, execute (built by the chosen action, with its own phases), finish.
-- Execute states are built as: move, pause, use the weapon, pause, retreat (lengths in pause.lua).
-- Planning lists the actions the worm can use by its preference, evaluates them in that order, a step a frame, and has the best one build the execute state.
-- A choice's score is preference times evaluation, both from 0 to 1, so evaluating stops once the next preference cannot beat the best score.
-- One line "BRAIN turn N PASS|FAIL|IDLE" per turn says what was done (IDLE: nothing scored); "wkai=brain-free" lets a worm fly without a jet pack in stock, for tests.

local hsm = require("hsm")
local pause = require("pause")
local scoring = require("scoring")
local worms = require("worms")
local profiles = require("profiles")
local telemetry = require("telemetry")

local M = {}

-- Actions planning chooses from. To add one: a module like these, a line here and a preference below.
M.actions = { require("action_crates"), require("action_bazooka"), require("action_grenade"), require("action_magic_bullet"), require("action_homing_missile"), require("action_homing_pigeon"), require("action_ledge_drop"), require("action_jetpack_attack"), require("action_close"), require("action_jetpack"), require("action_advance"), require("action_tunnel"), require("action_drill"),
    require("action_teleport"), require("action_blast"), require("action_clear") }

-- How much a worm likes each action, from 0 to 1; an action left out is never used.
-- The last three are the ways through land for a worm with no shot and no walk: the torch across, the drill down, and the bazooka when neither will do.
-- Crates come before anything that ends the turn: the walk to one leaves the rest of the turn to be planned again.
-- The teleport is for a worm that cannot shoot, walk nearer or dig: a better place to stand, at the cost of the turn.
M.preferences = { crates = 0.95, bazooka = 1.0, grenade = 0.9, magic_bullet = 0.88, homing_missile = 0.86, homing_pigeon = 0.84, ledge_drop = 0.82, jetpack_attack = 0.8, close = 0.75, jetpack = 0.4, advance = 0.3, tunnel = 0.2, drill = 0.19, teleport = 0.1, blast = 0.08, clear = 0.07 }
-- The ways to move with no attack, kept in every weapon-only test mode so a worm with no use for the weapon does not sit still.
M.reposition = { jetpack = 0.4, advance = 0.3, teleport = 0.1 }
M.idle_turns_end = 6 -- The tunnel test leaves the match after this many turns in a row with nothing to dig.

M.settle_frames = 25 -- Frames a worm is left alone at the start of its turn.
M.fall_back_share = 0.8 -- Part of the time left a fall back after a failed move may take.
M.fall_back_step = 8    -- Pixels between the spots looked at for it.
M.fall_back_wait = 60   -- Frames it waits for the worm to stand and the nav data.
M.verbose = true     -- Also log every change of state.

local count = 0
local idle_run = 0
local turn, machine

local function say(text) wa.log("BRAIN " .. text) end

-- A worm's preference for an action; the place to give worms their own tastes.
function M.preference(worm, action)
    -- "wkai=brain-bomb" is the bombing run's test: no other attack is used, and a worm with no run to fly may still fly somewhere better.
    -- "wkai=brain-tunnel" is the blow torch's test: nothing else is used, and a worm without a torch is given one.
    if ai.arg("wkai") == "brain-tunnel" then return action.name == "tunnel" and 1 or M.reposition[action.name] or 0 end
    -- "wkai=allytest" puts a team mate by the worm and allows only the torch and the drill.
    if ai.arg("wkai") == "allytest" then return ({ tunnel = 0.2, drill = 0.19 })[action.name] or 0 end
    -- "wkai=brain-dig" tests the ways through land: no shots at worms, no flying, and a drill is handed out.
    if ai.arg("wkai") == "brain-dig" then return ({ advance = 0.3, tunnel = 0.2, drill = 0.19, blast = 0.08, clear = 0.07 })[action.name] or 0 end
    -- "wkai=brain-clear" tests the guns as digging tools: a gun is handed out each turn and nothing else is used but the moves.
    -- "wkai=brain-melee" tests the close-range attacks: one of the weapons is handed out each turn and nothing else is used but the moves.
    if ai.arg("wkai") == "brain-melee" or ai.arg("wkai") == "closetest" then return action.name == "close" and 1 or M.reposition[action.name] or 0 end
    -- "wkai=brain-ledge" tests the drops over ledges: dynamite and mines are kept in stock and nothing else is used but the moves.
    if ai.arg("wkai") == "brain-ledge" then return action.name == "ledge_drop" and 1 or M.reposition[action.name] or 0 end
    if ai.arg("wkai") == "brain-clear" then return action.name == "clear" and 1 or M.reposition[action.name] or 0 end
    -- "wkai=brain-crates" puts crates in the worm's reach and uses nothing but the walk to them; "wkai=brain-teleport" hands out a teleport and uses nothing else.
    if ai.arg("wkai") == "brain-crates" then return action.name == "crates" and 1 or M.reposition[action.name] or 0 end
    if ai.arg("wkai") == "brain-teleport" then return action.name == "teleport" and 1 or M.reposition[action.name] or 0 end
    -- "wkai=brain-homing" restocks the three homing weapons each turn and uses nothing else but the walk nearer; a different one comes first each turn.
    -- "wkai=brain-bullet" is the same with the magic bullet alone.
    if ai.arg("wkai") == "brain-bullet" then return action.name == "magic_bullet" and 0.9 or M.reposition[action.name] or 0 end
    if ai.arg("wkai") == "brain-homing" or ai.arg("wkai") == "stack-homing" then
        if action.name == M.homing_first then return 0.9 end
        return ({ magic_bullet = 0.88, homing_missile = 0.86, homing_pigeon = 0.84 })[action.name] or M.reposition[action.name] or 0
    end
    if ai.arg("wkai") == "brain-bomb" or ai.arg("wkai") == "bomb-dim" then return ({ jetpack_attack = 1 })[action.name] or M.reposition[action.name] or 0 end
    return M.preferences[action.name] or 0
end

-- The actions the worm can use now, most preferred first.
local function candidates(t)
    local list = {}
    for _, action in ipairs(M.actions) do
        local preference = scoring.clamp(M.preference(t.worm, action))
        local usable, why = action.usable(t)
        -- An action whose move failed earlier in the turn is not tried again in it.
        if usable and t.gave_up and t.gave_up[action.name] then usable, why = false, "given up earlier this turn" end
        if usable and preference > 0 then list[#list + 1] = { action = action, preference = preference }
        else say(string.format("turn %d: %s left out: %s", t.number, action.name, usable and "no preference for it" or tostring(why))) end
    end
    table.sort(list, function(a, b) return a.preference > b.preference end)
    return list
end

-- Gives the next candidate one frame of evaluation and keeps the highest score in t.best; true once no candidate is left that could beat it.
local function evaluate_next(t)
    local list = t.candidates
    local candidate = list[t.next]
    if not candidate then return true end
    -- An evaluation is at most 1, so this one and all after it score at most their preference.
    if t.best and candidate.preference <= t.best.score then
        say(string.format("turn %d: %d not evaluated: preference %.2f and lower cannot beat %.2f", t.number, #list - t.next + 1, candidate.preference, t.best.score))
        return true
    end
    -- An evaluator may take several frames: it returns nil until it has its score.
    candidate.evaluator = candidate.evaluator or candidate.action.evaluator(t)
    local evaluation = candidate.evaluator:evaluate()
    if evaluation == nil then return false end
    evaluation = scoring.clamp(evaluation)
    t.next = t.next + 1
    candidate.score = candidate.preference * evaluation
    say(string.format("turn %d: %s: preference %.2f x evaluation %.2f = %.2f: %s", t.number, candidate.action.name, candidate.preference, evaluation, candidate.score,
        candidate.evaluator.note or ""))
    if candidate.score > 0 and (not t.best or candidate.score > t.best.score) then t.best = candidate end
    -- Kept for the repro record of a turn that goes wrong; an evaluator marks a zero that is no problem as `quiet`.
    t.notes[candidate.action.name] = { note = candidate.evaluator.note, score = candidate.score, info = candidate.evaluator.info }
    if candidate.score <= 0 and not candidate.evaluator.quiet then t.problem = true end
    return false
end

local base = {
    turn = { initial = "await_ready" },

    -- Waits for the worm to come to rest and for nav data that matches the land, then a moment more, as a person looks before acting.
    await_ready = {
        parent = "turn",
        -- Entered again after a walk that only brought the worm nearer: the rest of the turn is planned from there.
        -- The worm is marked as having had input, as a player's first key press does: one resting on a crate collects it and drops to the ground before anything is planned.
        enter = function(t)
            t.waited, t.think_until = 0, nil
            ai.collect(t.worm)
        end,
        update = function(t)
            t.waited = t.waited + 1
            if not t.think_until then
                if t.waited >= M.settle_frames and nav.ready() then t.think_until = t.waited + pause.frames(pause.think) end
                return
            end
            if t.waited >= t.think_until and nav.ready() then return "planning" end
        end,
    },

    -- Each frame one action gets one step of its evaluation, so a turn's planning is spread over frames.
    planning = {
        parent = "turn",
        enter = function(t)
            t.enemies = worms.enemies(t.worm)
            scoring.mates = worms.allies(t.worm)
            t.candidates, t.next, t.best = candidates(t), 1, nil
            t.notes, t.problem = {}, false
            t.plan_ms, t.plan_frames, t.plan_worst_ms = 0, 0, 0
        end,
        update = function(t)
            local started = ai.clock_ms()
            local done = evaluate_next(t)
            local took = ai.clock_ms() - started
            t.plan_ms = t.plan_ms + took
            if not done then
                t.plan_frames = t.plan_frames + 1
                t.plan_worst_ms = math.max(t.plan_worst_ms, took)
                return
            end
            local best = t.best
            if not best then
                t.ok = t.advanced or t.crated
                t.result = (t.advanced or t.crated) and (tostring(t.note) .. ", then nothing to do") or "nothing to do"
                return "finish"
            end
            -- The winner builds its states, which go inside execute under its name.
            local name = best.action.name
            local built = best.evaluator:build()
            t.action = name
            t.states[name] = { parent = "execute", initial = name .. "." .. built.initial }
            for state, handlers in pairs(built.states) do
                t.states[name .. "." .. state] = { parent = name, enter = handlers.enter, update = handlers.update, exit = handlers.exit }
            end
            return name
        end,
    },

    -- The chosen action's states are added here by planning.
    execute = { parent = "turn" },

    -- After a failed move with little time left: the worm goes to the best cover it can still get to, then the turn ends.
    fall_back = {
        parent = "turn",
        enter = function(t) t.fall_back, t.fall_waited = nil, 0 end,
        update = function(t)
            if t.fall_back then
                if t.fall_back.running then return end
                t.result = string.format("%s; fell back to %d,%d: %s", tostring(t.result), t.fall_spot.x, t.fall_spot.y, t.fall_back.status)
                return "finish"
            end
            t.fall_waited = t.fall_waited + 1
            local left = ai.turn_status():time_remaining() or 0
            if left <= 0 or t.fall_waited > M.fall_back_wait then return "finish" end
            if not nav.ready() then return end
            local reach = nav.reach(t.worm, { seconds = left * M.fall_back_share })
            local spot = scoring.best(reach.ground:spots(M.fall_back_step), worms.enemies(t.worm))
            if not spot or scoring.distance(spot, t.worm) < 4 then
                t.result = tostring(t.result) .. "; no better place to fall back to"
                return "finish"
            end
            t.fall_spot, t.fall_back = spot, reach.ground:move_to(spot)
            say(string.format("turn %d: falling back to %d,%d with %.1f s left", t.number, spot.x, spot.y, left))
        end,
    },

    -- Ends the turn: a worm that used no weapon skips its go, one that did has its retreat time running.
    finish = {
        parent = "turn",
        enter = function(t)
            local status = ai.turn_status()
            telemetry.turn_end(t.ok and "PASS" or t.action and "FAIL" or "IDLE", t.action, t.advanced or t.crated)
            say(string.format("turn %d %s: worm %d, %s: %s; planned in %.1f ms over %d frames (%.1f ms at most in one), %.1f s left%s", t.number, t.ok and "PASS" or t.action and "FAIL" or "IDLE", t.worm.id, t.action or "no action",
                tostring(t.result), t.plan_ms or 0, t.plan_frames or 0, t.plan_worst_ms or 0, status:time_remaining() or -1, status:is_in_retreat_time() and " of retreat" or ""))
            -- Where the worm stands at the end, when that is by a ledge that hurts or drowns.
            local danger = nav.ready() and scoring.ledge_danger(t.worm) or 0
            if danger > 0 then say(string.format("turn %d: ends %d,%d by a dangerous ledge (danger %.2f)", t.number, math.floor(t.worm.x), math.floor(t.worm.y), danger)) end
            local crowd = scoring.crowd_danger(t.worm)
            if crowd > 0 then say(string.format("turn %d: ends %d,%d near a team mate (danger %.2f)", t.number, math.floor(t.worm.x), math.floor(t.worm.y), crowd)) end
            -- A turn that failed, or that found nothing to do for a reason worth a look, is kept with its land for study.
            if ai.repro and (t.action and not t.ok or not t.action and t.problem) then
                ai.repro(t.action and "brain_fail" or "brain_idle", { turn = t.number, worm = t.worm, start = t.start, action = t.action, result = tostring(t.result),
                    enemies = t.enemies, actions = t.notes, plan = t.best and t.best.evaluator.info }, t.marked or false)
            end
            -- The tunnel test is over once every worm has stopped digging: the match is left instead of idling on.
            idle_run = (t.ok or t.action) and 0 or idle_run + 1
            if t.free_torch and idle_run >= M.idle_turns_end and ai.leave_match then
                say(string.format("tunnel test over: %d turns in a row with nothing to dig", idle_run))
                ai.leave_match()
            end
        end,
        update = function(t)
            if t.ended or ai.turn_status():is_in_retreat_time() then return end
            t.ended = ai.use(t.worm, "skip_go")
        end,
    },
}

-- The test modes let a worm fly without a jet pack in stock.
local free_jetpack = ai.arg("wkai") == "brain-free" or ai.arg("wkai") == "brain-bomb" or ai.arg("wkai") == "bomb-dim"

function M.on_turn(worm)
    -- A turn the game ended before the machine got to finish still gets its line.
    if machine and not machine:is_in("finish") then
        say(string.format("turn %d %s: worm %d, %s: the turn ended in state %s%s", turn.number, turn.ok and "PASS" or "FAIL", turn.worm_id, turn.action or "no action",
            tostring(machine:current()), turn.note and " (" .. turn.note .. ")" or ""))
        telemetry.turn_end(turn.ok and "PASS" or "FAIL", turn.action, turn.advanced or turn.crated)
    end
    count = count + 1
    telemetry.turn_start(worm, count)
    -- Each turn has its own table of states, since the execute states are built for the turn.
    local states = {}
    for name, state in pairs(base) do states[name] = state end
    turn = { number = count, worm = worm, worm_id = worm.id, start = { x = math.floor(worm.x), y = math.floor(worm.y) }, notes = {}, waited = 0, states = states, free_jetpack = free_jetpack, free_torch = ai.arg("wkai") == "brain-tunnel", profile = profiles.of(worm), agile = profiles.of(worm, "agi") }
    local stats = ai.stats(worm)
    say(string.format("turn %d: worm %d is %s, %s with its hands%s", count, worm.id, turn.profile.name, turn.agile.name, stats and string.format(" (int %d, str %d, agi %d)", stats.int, stats.str, stats.agi) or ""))
    -- In a test launch every worm has a parachute, so that routes with parachute drops are planned and seen.
    if ai.arg("wktest") and worm:ammo("parachute") == 0 then
        worm:ammo("parachute", { set = 1 })
        say(string.format("turn %d: no parachute in stock, one given", count))
    end
    if ai.arg("wkai") == "brain-homing" or ai.arg("wkai") == "stack-homing" then
        -- All three are restocked each turn and they take turns at being tried first, so each is seen.
        local names = { "magic_bullet", "homing_missile", "homing_pigeon" }
        for _, name in ipairs(names) do worm:ammo(name, { set = 1 }) end
        M.homing_first = names[(count - 1) % #names + 1]
    end
    -- The bombing run's tests keep dynamite in stock, so a long match does not end in turns with nothing to drop.
    if (ai.arg("wkai") == "brain-bomb" or ai.arg("wkai") == "bomb-dim") and worm:ammo("dynamite") == 0 then worm:ammo("dynamite", { set = 1 }) end
    if ai.arg("wkai") == "brain-bullet" then
        worm:ammo("magic_bullet", { set = 1 })
        worm:ammo("homing_missile", { set = 0 })
        worm:ammo("homing_pigeon", { set = 0 })
    end
    machine = hsm.new(states, turn, M.verbose and function(name) say("turn " .. turn.number .. ": -> " .. name) end or nil)
    machine:go("turn")
end

function M.on_frame(worm)
    turn.worm = worm
    telemetry.frame(worm)
    machine:update()
end

return M
