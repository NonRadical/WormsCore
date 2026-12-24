# Weapon planning

How we expect a computer-controlled worm to choose and carry out what it does with a weapon. This is the intended design. Built so far: `wkAI.dll`, which adds the `nav` and `ai` tables to WormForge's own Lua through its native bridge, moves as polled handles (`set:move_to`) and a first `ai.use` with the rule for a worm in flight (see `wkAI/README.md`). The task layer, aiming and the plans themselves are not built yet. Note: this design was written for a Lua with coroutines; AI scripts now run as WormForge packs, where coroutines are off, so tasks will be polled state machines unless that changes.

## Goals

- Adding a weapon means adding one script file, not editing the planner.
- Plans are written in Lua, so they can be changed without rebuilding a DLL.
- A plan can span many frames and react while it runs (fly somewhere, and drop dynamite if an enemy passes underneath on the way).
- Movement is never re-implemented per weapon: every plan asks wkNav where the worm can go.

## Where it lives

- A standalone module of its own (working name `wkAI.dll`), next to the others. The stock `wkLua.dll` is not modified.
- The module hosts its own Lua VM with coroutines enabled. WormForge's VM has them switched off, so plans cannot run there.
- The native side provides three things to Lua: world reads (worms, health, wind, inventory), wkNav queries (reach, access, flight plans) and movement actions (walk, jump, fly).
- Scripts advance exactly once per simulation frame, from the worm input hook, and use the game's random number generator. That keeps a match reproducible.

## One weapon, one plan

Each weapon is a Lua table with the same three functions:

```lua
return {
    weapon = "dynamite",

    -- May this worm use the weapon at all this turn?
    -- Checks the inventory, the scheme's delay and the worm's own taste for the weapon.
    can_use = function(worm, world) ... end,

    -- Every way the weapon could be used now, each with a score.
    -- Gets the worm's reach from wkNav, so an option is never somewhere the worm cannot get to.
    options = function(worm, world, reach) ... end,

    -- Carries out one option. Runs as a coroutine over as many frames as it needs.
    execute = function(worm, option, tasks) ... end,
}
```

- `can_use` is cheap and runs for every weapon.
- `options` returns a list of `{ score, target, stand_at, ... }`. The fields past `score` belong to the plan and are handed back to its `execute` untouched.
- `execute` is the only part that presses keys, and only through the shared actions.

## A turn

1. Query wkNav once for the worm: ground reach, jet pack reach, time left.
2. Ask every plan whose `can_use` passes for its options.
3. Pick an option. A strong worm takes the best score, a weak one picks more loosely (it may also be offered drops that hurt, see `bCanTakeLethalDrops` in wkNav).
4. Run that plan's `execute` until it finishes, fails or the turn ends.
5. On failure, pick again from what is still possible in the time left.

## Scoring

- Scores are in one unit across all weapons: expected damage dealt, minus expected damage taken, in health points.
- Kills, drownings and pushing a worm into a mine count as the health they remove.
- Costs are subtracted in the same unit: travel time, fuel, using up a rare weapon, ending the turn in a bad spot.
- Personality (per team or per worm) is a set of weights on these terms, not special cases in a plan.

## Tasks

Plans are built from tasks, which are coroutines the module resumes each frame.

| Call | Meaning |
| --- | --- |
| `tasks.spawn(fn)` | Start a task alongside the current one. |
| `tasks.wait_frame()` | Give up the rest of this frame. |
| `tasks.wait(task)` | Wait until another task ends and get its result. |
| `tasks.race(a, b, ...)` | Run several, finish when the first one does, cancel the rest. |
| `tasks.cancel(task)` | Stop a task. Its cleanup releases any keys it holds. |

Shared actions are tasks too: `move.walk_to`, `move.jump`, `move.fly_to`, `aim.at`, `fire.press`, `fire.hold`. They report success or the reason for failure.

## Example: fly, and bomb on the way

```lua
execute = function(worm, option, tasks)
    local flight = tasks.spawn(function() return move.fly_to(worm, option.stand_at) end)

    local watch = tasks.spawn(function()
        while true do
            local enemy = world.enemy_below(worm, 60)
            if enemy and dynamite.can_use(worm, world) then
                fire.drop(worm, "dynamite")
                return
            end
            tasks.wait_frame()
        end
    end)

    local landed = tasks.wait(flight)
    tasks.cancel(watch)
    return landed
end
```

The flight does not know about the dynamite, and the watcher does not know how to fly. This is the reason for coroutines instead of one state machine per weapon.

## Rules for plan authors

- No weapon is special-cased outside its own file.
- No path checking in a plan: ask wkNav. If the answer is missing something, fix wkNav.
- No shared mutable state between plans. A plan keeps what it needs in its option and its locals.
- No clock, no file access and no `math.random` in a plan.
- A plan must cope with being cancelled on any frame.

## Order of work

1. Module skeleton: Lua VM, per-frame resume, task layer.
2. Actions: `fly_to` (moved over from wkTest's flight pilot), then walk and jump.
3. World reads and wkNav queries exposed to Lua.
4. The turn loop with two simple plans (a thrown weapon and a melee weapon) to prove the interface.
5. Plans that act during movement, starting with the dynamite example above.

## Open questions

- Whether hitting the ground hard ends the worm's turn, which matters for plans that take a hurting drop.
- How WA records computer turns in replays, and whether our inputs are captured the same way.
- Ninja rope movement: wkNav has no rope links yet.
