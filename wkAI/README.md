# wkAI

A WormKit module for Worms Armageddon 3.8.1 that gives WormForge packs what a computer-controlled worm needs: the navigation data of `wkNav.dll`, moves, and a call that uses a weapon. It has no Lua of its own. It adds two tables, `nav` and `ai`, to the Lua that `wkLua.dll` runs packs in, so an AI script is an ordinary pack and uses `wa.*` next to them.

The task layer, aiming and weapon plans are not built yet (see `navigation/weapon-planning.md`).

## Requirements

- A `wkLua.dll` with the native bridge: it exports `wkLua_RegisterNative(name, api_version, open)` and the Lua C API. The stock build does not have it; on a stock `wkLua.dll` this module does not load.
- `wkNav.dll`, built from the same sources.

## How it plugs in

- At load the module registers an opener with `wkLua_RegisterNative`, as module `wkAI` with an API version (1 now). WormForge calls it on the Lua of every match, before the packs run, and it sets the globals `nav` and `ai`. The version goes up when `nav` or `ai` changes in a way older packs cannot use.
- A pack declares the module in `mod.toml`: `[requires]` then `native = { wkAI = 3 }`, the number being the lowest version it works with. When the module is missing or older, WormForge does not run the pack and logs why.
- The module links against the Lua functions `wkLua.dll` exports, so everything happens on WormForge's interpreter.
- That Lua raises errors with `longjmp`. The module is built with `/EHa` so an error unwinds its C++ objects, and the opener checks this once and refuses to register if it does not hold.
- WormForge's rules still apply to the pack: no coroutines, and sim writes only inside its callbacks.

## A pack that uses it

```lua
wa.on.worm_message(function(worm, msg)
  if not worm.turn then return end
  ai.tick()                                -- calls the on_done of a move that has ended
  -- decide and act for `worm` here
end, { msgs = { wa.msg.FRAME_FINISH } })
```

- Anywhere a position is wanted, pass a WormForge worm or `{x=, y=}`.
- `mods/ai` in this workspace is such a pack: it takes the place of the stock computer player: `init.lua` calls `ai.replace_cpu(true)` and then a script's `on_turn(worm)` and `on_frame(worm)` for each worm of a computer team (players' worms are left alone; the script is `brain.lua` unless `wkai=<name>` on the command line picks another); `selftest.lua` and `movetest.lua` are test scripts, and `brain.lua` is a worm's turn as a state machine (see The turn machine).

## The `ai` table

| Call | Returns |
| --- | --- |
| `ai.tick()` | Nothing. Calls the `on_done` of a move that has ended. Call it once a frame. |
| `ai.use(worm, weapon, {hold=1, force=false, aim=, facing=, power=, fuse=, charge=false})` | True, or false and a reason. See Weapons. |
| `ai.is_using()` | True while a use holds the fire key down. |
| `ai.shot(from, target, {weapon=, wind=, error=, rate=, fast=})` | The aim and power that send a bazooka shell or a grenade nearest to the target, or nil. See Shots. |
| `ai.apply_aim_error(shot, {aim=, power=, fuse=})` | A copy of a shot with random error on the named fields. See Shots. |
| `ai.can_use(worm, weapon)` | True, or false and a reason. |
| `ai.teleport(worm, pos)` | Selects the teleport and sends the worm to `pos` (a standing position or open air). True, or false and a reason: the game refuses a place where the worm would overlap land or a crate (12 px beside a crate is refused, 16 is taken). The worm stands there about 120 frames later and the turn ends. |
| `ai.target(worm, weapon, pos)` | Selects a homing weapon and puts its marker at `pos`, as a player's click on the land does. True, or false and a reason. `ai.use` then fires it. See Homing weapons. |
| `ai.homing(weapon)` | What the game's weapon table says about a homing weapon: `arm_frames`, `homing_frames`, `avoids_land`, `charged`, `power`. |
| `ai.homing_shot(from, target, {weapon=, marker=, rate=, fast=})` | The aim and power that bring a homing weapon nearest to the target, or nil. See Homing weapons. |
| `ai.homing_path(from, {weapon=, marker=, aim=, power=, facing=})` | The model's flight of one homing shot, frame by frame. |
| `ai.usable_in_flight(weapon)` | Whether a worm in flight may use it. |
| `ai.turn_status()` | An object that reads the turn when asked: `status:time_remaining()` is the seconds the worm still has (the retreat time once a weapon use has started it, otherwise the turn clock; nil outside a match) and `status:is_in_retreat_time()` says which; `status:retreat_time(flying)` is the retreat the scheme gives after a weapon use, in seconds (`flying` true or false picks the value for a worm in the air or on the ground; left out, it goes by the worm with the turn). |
| `ai.arg(name)` | The value of `name=value` on the game's command line, or nil. |
| `ai.is_cpu(worm)` | True when the worm's team is played by the computer. |
| `ai.stats(worm)` | The worm's stats from its team folder's roster, `{int=, str=, agi=}` (0 to 100 each), or nil when it has none. See Stats. |
| `ai.peek(address, offset)` | The 32-bit value at an address in the game, or nil when it cannot be read. For test scripts that measure the game (`wa.missiles.all()[n].id` is a missile's address). |
| `ai.repro(kind, data, marked)` | Keeps a record of a failure for study: see Repro records. Returns false when records are off. With `marked` true the record gets the land kept by the last `ai.repro_mark()`. |
| `ai.repro_mark()` | Keeps the land as it is now for a later record, for a failure only known after the land has changed (a shot). |
| `ai.leave_match()` | Ends the match as quitting from the Escape menu does. For tests with nothing left to do. |
| `ai.replace_cpu(on)` | Switches the stock computer player off (or back on) for this match, so a pack can move its worms. It is on again at the next match. |
| `ai.clock_ms()` | Milliseconds on the machine's clock, for timing a script only. |

## Navigation

Times are in frames (50 a second). The data follows the land with a delay of a frame or two: wait for `nav.ready()` after something changed.

```lua
nav.ready()                      -- true once the data matches the land as it is now

local reach = nav.reach(worm, {
    seconds      = nil,          -- default: time left in the turn (less for a worm with low agility, see Stats); 0 = no limit
    lethal_drops = false,        -- also offer drops that hurt
    parachute    = nil,          -- use parachute drops; default: whether the worm has a parachute
    fuel         = nil,          -- default: what the scheme gives a jet pack
    fuel_scale   = 1,            -- plan flights as if the worm had this many times its fuel (over 1: flights it may not finish)
    drop_at      = nil,          -- an air position where a weapon is let go, see Bombing runs
    retreat_seconds = nil,       -- with drop_at; default: the scheme's retreat time for a worm in flight
})

reach.ground                     -- walking, jumping, dropping
reach.air                        -- ground that needs a flight; searched on first use
reach:has_air()                  -- whether a flight could start here (does not run the search)
```

- `reach.ground` is ready when `nav.reach` returns. `reach.air` runs the flight search the first time it is used, so a plan that finds what it wants on the ground never pays for it.
- `reach.air` holds only what the ground set does not. A flight that lands and walks on counts as air.
- A flight starts from where the worm is now, with the full time. Walking first and flying from a better spot is not searched.
- A reach keeps the data it was made from, so it stays usable after the land changes, but it then describes the old land.

Both sets answer the same questions:

| Call | Returns |
| --- | --- |
| `set:areas()` | Ground: `{id, need, frames, length, closed}`, `need` is `"walk"`, `"drop"`, `"jump"`, `"parachute_drop"` or `"lethal_drop"`. Air: `{id, fuel, frames, length, closed, direct, landing}`, cheapest flight first. |
| `set:spans(area)` | Stretches of standing ground: `{platform, area, x0, x1, y0, y1, frames}`. All of them without an argument. |
| `set:spots(step)` | Standing positions every `step` columns (default 8): `{x, y, platform, area, frames}`. |
| `set:contains(pos)` | Whether the worm can stand there in time. |
| `set:frames_at(pos)` | Earliest arrival, or nil. |
| `set:nearest(pos)` | The closest standing position in the set, or nil. |
| `set:route(pos)` | How to get there, or nil. See below. |

Routes:

```lua
reach.ground:route(pos)  -- { {kind, from, to, frames, over}, ... }
reach.air:route(pos)     -- { flight = {points, fuel, frames, landing}, after = { moves from the landing } }
```

- `kind` is `"walk"`, `"drop"`, `"jump"`, `"high_jump"`, `"backflip"`, `"parachute_drop"` or `"lethal_drop"`. `over` is set on a lethal drop: pixels over the highest drop that does not hurt.
- Parachute drops: a fall off a platform's end long enough to hurt, taken under a parachute, which costs no health. They are part of the ground reach of a worm that has a parachute (`reach.parachute` says whether they were used). The parachute drifts with the wind, so a drop's landing changes with it and the links are made again when the wind changes.
- `route.has_parachute_drop` is true on a ground route with such a drop (on an air route: in the moves after the landing), so a decision maker can rate it down. `need == "parachute_drop"` marks what is only reached that way.
- `flight.points` are the corners of the flight path, from the worm to the landing.

Facts about a place:

| Call | Returns |
| --- | --- |
| `nav.stand(pos)` | The standing position at or just under a point, or nil. |
| `nav.spot(pos)` | `{x, y, platform, area, wet, hazard, closed, headroom, open_sky}`, or nil. |
| `nav.over_safe_drop(move)` | The move's `over`, or 0. |
| `nav.obstacles(kind)` | What is stamped into the land of the data, a list of `{kind, x, y, left, top, right, bottom, id}`: `kind` is `"worm"`, `"oil_drum"` or `"other"`, the four sides are the box of its collision mask, `id` is there for a worm. Pass `"worm"` or `"oil_drum"` to get only those. The worm whose turn it is is not an obstacle. |
| `nav.ledges()` | Every ledge of the map: a platform's end with no ground to step onto. `{x, y, facing, kind, depth, land = {x, y}, platform}`; `kind` is `"drop"` (costs no health), `"fall"` (hurts) or `"water"` (into the water or off the map, `land` then at the water line). |
| `set:ledges()` | On `reach.ground` or `reach.air`: the ledges the set gets to, each with `frames`. |
| `nav.ledge_near(pos, within)` | The ledges that hurt or drown near a standing position, one a side at most, nearest first: a ledge plus `distance` (columns to walk, default limit 120) and `descent` (pixels it lies below the position). A safe drop or a wall on the way ends the search. |
| `nav.obstacle_near(pos, kind, within)` | The nearest obstacle (of that kind, when given) and its distance in pixels to the box, 0 inside it; nil when there is none, or none within `within`. |

## Moves

The usual order: ask for the reach, score its spots, pick one, ask for the move, then poll it.

```lua
local move = reach.ground:move_to(spot, {      -- or reach.air:move_to
    within          = 4,       -- pixels from the spot that count as there
    reserve_seconds = 0,       -- fail as "late" once it cannot arrive with this much turn time left
    replan          = true,    -- plan the way again when the worm ends up off it
    face            = nil,     -- "left", "right", or a worm or position to face on arrival
    on_done         = nil,     -- function(move), called from ai.tick() once it is done or has failed
    hold_at_drop    = false,   -- with a drop point: hover over it until move:release() (150 frames at most)
    flight_speed    = 1,       -- share of the pilot's cruise speed, 0.3 to 1; a slow flight burns more fuel than its plan counts
})

function on_frame(worm)
    if move.status == "done" then ... end
end
```

- The move belongs to the worm the reach was made for, and uses the way the reach found, so it matches what the spots were scored with.
- The jet pack is only used by `reach.air:move_to`. It takes one from the team's stock and fails with `no_jetpack` when there is none.
- One move at a time: a new request cancels the one in progress.
- The module presses the worm's keys every frame. The pack's callbacks keep running, so a script can watch the worm and act during a move.

| Field | Meaning |
| --- | --- |
| `move.status` | `"running"`, `"done"`, `"failed"` or `"cancelled"`. |
| `move.reason` | Why it failed, see below. |
| `move.running` | True while it runs. |
| `move.flying` | True while the flight part is in the air. |
| `move.step` | `{kind, index, count}`: what it is doing now; `kind` is a route kind or `"flight"`. |
| `move.frames` / `move.frames_left` | Frames so far, and an estimate of what is left. |
| `move.fuel_used` | Jet pack fuel burned. |
| `move.has_parachute_drop` | True when the plan being followed has a parachute drop. The move selects the parachute at the edge and the weapon from before once it has landed; with none left it plans again without (`reason` `"no_parachute"` if nothing else works). |
| `move.replans` | How many times the move planned its way again (0 = every drop and jump landed where the plan said). |
| `move.target` | Where it is going. |
| `move:cancel()` | Stops it. The worm settles where it is; `on_done` is not called. |

| `move.drop` / `move.at_drop` | With a drop point: where it is, and true once the worm has got to it. |
| `move.holding` / `move:release()` | With `hold_at_drop`: true while the worm hovers over the drop point, and the call that lets the flight go on. A weapon let go in flight keeps the worm's speed, so drop it from the hover. |

Reasons: `unreachable` (the spot is not in the set), `turn_over`, `hurt` (thrown by a blast, dying, drowning, frozen), `late`, `blocked` (no way is left), `stuck`, `fuel` (the pack ran dry), `no_jetpack`.

- After every drop and jump the worm's place is compared with the plan. Off by more than 8 px, the way is planned again from where it is, up to 6 times.
- A failed or cancelled move leaves the worm where it stopped. A worm still in the air drops out of its jet pack.
- A move asked for a spot outside the set returns a handle that has already failed; `on_done` is called for it by the next `ai.tick()`.
- `on_done` runs inside `ai.tick()` and not when the move ends, because WormForge only lets a pack act from inside its own callbacks.

## Weapons

WormForge's `worm:equip` selects a weapon and leaves firing to the Space key, so there is no pack call that fires one. `ai.use` is that call.

```lua
ai.can_use(worm, "dynamite")              -- true, or false and the reason
ai.use(worm, "dynamite", { hold = 1 })    -- selects it, presses fire, lets go after `hold` frames
ai.usable_in_flight("dynamite")
worm:ammo("dynamite")                     -- WormForge's own call for the count
```

- A weapon is named as in WormForge (`"bazooka"`, `"jet_pack"`, `"skip_go"`, ...) or by its slot number.
- Every use goes through one check. Reasons: `unknown`, `not_active`, `busy` (a use is still holding fire), `flying`, `no_ammo`, `no_time`.
- `no_time`: the worm has a move running that would not be finished when the retreat time runs out. A weapon use starts the retreat clock (the scheme has one length for a worm on the ground and one for a worm in flight, 3 and 5 seconds in the quick game) and the turn ends with it, wherever the worm is. The estimate of what is left of the move must fit with 30% to spare. `ai.use(worm, weapon, { force = true })` uses the weapon anyway. Tools that leave the turn clock running (jet pack, rope, bungee, parachute, select worm, the utilities) are not checked.
- A worm on the jet pack keeps flying after a drop, and the pack burns no fuel during the retreat time.
- While a worm is in flight only weapons that are dropped may be used: dynamite, mine, sheep, mole bomb, salvation army, MB bomb, skunk, ming vase, mad cow, old woman. Anything else is refused with `flying`.
- The fire and release go to the worm as WA's own messages, so packs that listen for `FIRE_WEAPON` see them.
- `aim` is 0 straight down, 0.5 level, 1 straight up, on the side `facing` (-1 left, 1 right). `power` (0 to 1) is what the shot leaves with: the worm starts charging and is let go on the next frame at that power. `fuse` is in seconds, 1 to 5. Using a weapon ends the turn as it does for a player.

## Shots

```lua
local shot = ai.shot(spot, enemy, { weapon = "grenade", wind = wa.world.wind() })   -- "bazooka" or "grenade"
-- shot.aim, shot.power, shot.facing, shot.fuse (grenade), shot.frames, shot.x, shot.y (where it goes off), shot.miss (pixels from the target)
if shot and shot.miss < 40 then ai.use(worm, "grenade", shot) end
```

- The solver flies tries through the land of the navigation data and returns the one that goes off nearest the target, so the caller decides from `miss` whether it is worth firing. `from` is where the worm will stand; it need not be there yet.
- Other worms and oil drums are part of that land, so a shell that reaches the target goes off on it.
- The flight rules come from the game. The launch is the game's own (0x51CB60, 0x51C3D0): the aim and power as the worm's fields hold them, the direction from the game's sine table (0x6A1860, 1024 steps a circle, straight lines between entries; a worm facing left has its angle mirrored before the lookup, so left and right shots differ by a few units), and the speed is direction times power, floored, times 24 px a frame. A bazooka shell starts 14 px from the worm along the aim, is pushed by the wind every frame and goes off on contact. A grenade is flown as the game flies it (frame routine 0x4FCDF0, sweep 0x4FBDC0, bounce 0x4FF490, all in 16.16 fixed point): it starts at the worm's exact position, ignores the wind, and its collision mask is a box 7 px wide and 5 high. Each frame gravity is added, then the grenade is moved along its speed: the longer axis a whole pixel at a time, the other in proportion. A blocked step puts it back at the edge of its pixel and bounces it: a wall gives back 0.6 of the sideways speed, a floor or ceiling 0.3 of the other, and the axis not hit keeps 0.96. After a first bounce the rest of the frame is flown at the new speed, after a second the rest is lost. A bounce that leaves |vx| + |vy| under 0.4 stops it. Land always blocks; another body (the thrower, which is added to the land for the flight) only when the grenade did not overlap it where that stretch of the move began, so a grenade leaves its thrower and then bounces off it like anything else.
- In test matches shells went off 0 to 7 px from the planned point. The grenade rules were checked one frame at a time against 4192 recorded frames of real throws with no frame off, and in the next test every grenade that stayed on land (14 of 14) ended exactly where the model put it after up to 250 frames of bouncing and rolling (`shottest.lua` compares every frame and keeps each throw with its land as a `shot_test` record). Before, with a simplified bounce, grenades left the model at their first bounce and ended 50 to 290 px off. What can still differ: things in the way that the data does not hold (crates and mines), land that changes during the flight, and schemes with other bounce rules (only the quick game's were read). Pass the worm itself as `from` when it is about to fire: a part of a pixel in its position moves the bounces.
- `shot.grazes` is true for a shell that passes within 7 px of land on its way (not counting the ground by the shooter or where it ends): real shells have clipped land the model cleared by less. `shot.bounces` counts a grenade's hard bounces (not the hits of rolling along the ground); fewer is a little better, since each depends on single pixels of land.
- `ai.shot(..., {error = {aim=, power=, fuse=}})` picks the shot for how it holds up under that error, the same table `ai.apply_aim_error` takes. The 12 best tries (no two neighbours in aim and power) are flown again with aim and power off to each side (8 flights: 0.7 of the error along each axis, half of it into each corner; a fuse error counts the fuses a second either way at 0.15 each), and the try with the lowest average miss wins, the perfect flight counted twice. So a shot that skims land, or a throw whose bounces fall apart, loses to one with room. The result then has `expected_miss` (that average), `worst_miss` (the largest of them; a flight that leaves the map counts as 150 px or the distance to the target) and `closest` (the nearest any of them goes off to the shooter). In a test match the picks made this way missed by 20 px on average and 32 at worst when flown off their aim (shells; 21 and 39 for grenades), against 30 and 64 (40 and 80) for the picks made without it. Without `error` the shot is the one nearest the target, as before.
- `ai.shot(..., {rate = function(x, y, shot) return value end})` lets the script say what an explosion at a place is worth, higher is better: the shot is then picked by that value and no longer by its miss (friendly fire, a second enemy near by, a drum: whatever the function counts). The solver still looks for flights that go off near `target`; the function is asked once about each of the 12 best of them (and up to 12 of the finer pass), always about the shot as aimed, never about its flights off the aim: some tens of calls a shot. `shot` holds `miss, aim, power, frames, bounces, fuse, grazes` and, when `error` was given, what the off-aim flights did (`expected_miss, worst_miss, closest`; without one they repeat the perfect flight), so a function that thinks ahead can count them and one that does not can leave them. It is one table filled in again each call, so copy what is kept. Equal values fall back on the miss. The result gains `value`. The function runs inside the call and must return a number.
- `profiles.lua` in the pack `mods/ai` is how a worm's way of thinking is chosen: a profile holds the aim error its shots get, a function that makes its `rate` function for a shot, and traits (`foresight`: how much of the expected miss under its own error it counts, `friendly_fire`: how much it minds an explosion near itself or a team mate, `drums`: whether it sees oil drums the explosion would set off). `profiles.of(worm)` gives a worm's profile and the brain keeps it as `turn.profile`. Three so far: `sharp` (no error, sees all), `average` (some error, plans for it, misses drums) and `dim` (twice the error, plans for none of it, does not mind friendly fire solves its shots with `fast = true` and flies badly; the trait `solver` is passed on as `fast`, so `"guess"` works there too). A profile's `flying` trait is its jet pack skill, drawn once a turn by `profiles.flying(turn)` and used by the `jetpack` and `jetpack_attack` actions: `speed` (passed as `flight_speed`), `fuel_hope` (on some turns the flight is planned with `fuel_scale` over 1, so the worm may run dry on the way), `steady_speed` and `steady_frames` (how much sideways drift it calls a hover and how long it waits for one before a drop, so its dynamite is carried off line), `drop_off` (pixels its drop point may sit beside the target) and `blast_care` (share of the blast radius its retreat keeps). `wkprofile=<name>` on the command line gives every worm one profile; `wkai=brain-mixed` deals the three out by worm.
- `ai.apply_aim_error(shot, {aim=, power=, fuse=})` returns a copy of a shot with each named field off by a random amount up to the number given (`aim` and `power` in their own 0 to 1 units, 0.01 of aim is 1.8 degrees; `fuse` in whole seconds), small errors likelier than large ones. Fields left out or 0 are not touched. The copy stays within what the game takes (aim 0 to 1, power 0.01 to 1, fuse 1 to 5) and says what was done in `aim_error`, `power_error` and `fuse_error`; `x`, `y` and `miss` are still the plan's. The numbers come from `wa.random`, so call it from a simulation callback.
- `ai.shot(..., {fast = true})` is a rough solve for a worm that does not think hard: a grid four times coarser (a shell at 9 aims with the power that passes through the target, a grenade at 9 aims and 4 powers), no finer pass round the best, no `error` flights and no `rate` calls. The result is the nearest of those, marked `rough = true`, with `expected_miss` and `worst_miss` equal to `miss`. `fast = "guess"` flies one shot only: an aim halfway between straight at the target and straight up, with the power that would pass through the target if there were no land and no wind. It tells whether that guess comes near, nothing more. `ai.homing_shot` takes the same option: `true` tries 12 aims toward the target (3 powers for the charged missile), `"guess"` one aim a little above the line to the target at power 0.7.
- Only shots facing the target are tried. `ai.shot_path(from, {weapon=, aim=, power=, facing=, wind=})` gives the model's flight frame by frame and `nav.solid(x, y)` says whether a pixel is land, both for checking the model against the game.

```lua
-- During a flight, drop dynamite when an enemy is right below.
if move.running and worm.state == "jetpacking" and not dropped then
  for _, enemy in ipairs(enemies) do
    if math.abs(enemy.x - worm.x) < 20 and enemy.y > worm.y and nav.sees(worm, enemy) then
      dropped = ai.use(worm, "dynamite")
    end
  end
end
```

## Homing weapons

The homing missile, the homing pigeon and the magic bullet (`"homing_missile"`, `"homing_pigeon"`, `"magic_bullet"`) are used in two steps: a click on the land sets the target, then the fire key launches. Without a target nothing is launched.

```lua
local shot = ai.homing_shot(worm, enemy, { weapon = "homing_missile" })
if shot and shot.miss < 30 then
    ai.target(worm, "homing_missile", shot.marker)    -- step one: the marker
    -- a few frames later, if the script wants it to look like a person
    ai.use(worm, "homing_missile", { aim = shot.aim, facing = shot.facing, power = shot.power, charge = true })
end
```

- `ai.use` answers `"no_target"` for a homing weapon whose marker was not placed with `ai.target` for that worm and weapon. The marker is used up by the shot.
- The homing missile is charged like a bazooka. The pigeon and the bullet leave at a fixed power (0.33 and 0.66 in the stock game), so `power` and `charge` are ignored for them and `shot.power` is that figure.
- How they fly: launched like a shell (14 px out along the aim, 24 px a frame times power), gravity each frame, no wind, off on first contact. After the arm time (0.5 s; 0.1 s for the bullet) the missile steers toward the marker each frame, gaining up to 2 px a frame of speed toward it, 16 px a frame at most on either axis, until the homing time is over (3.5 s, 4.5 s, 9.9 s). The pigeon and the bullet also look up to 300 px ahead for land and turn away from it, flying at 12 px a frame while they do; the homing missile flies straight at the marker and into whatever is in the way. All times and powers are read from the game's weapon table, so a scheme that changes them is followed.
- `ai.homing_shot` flies tries through this model (both facings, aims 0.05 to 1, powers 0.2 to 1 for the charged one, then finer aims round the best) and returns the one going off nearest the target: `aim, power, facing, frames, x, y, miss, homed` (the steering started before it went off), `timed_out` (the homing time ran out first), `marker` and, with a `rate` function, `value`. The marker is the target's position unless `marker` gives another; `rate` works as for `ai.shot`. There is no `error` option yet.
- The model is the game's own arithmetic in 16.16 fixed point: over 12 test flights of the three weapons, steering and land avoidance included, every recorded frame matched exactly. A solve takes 3 to 10 ms.

## Stats

A worm of a team built from a folder (`User\Teams\<folder>\roster.json` beside `WA.exe`, see wkSkin) may have stats in its roster entry:

```json
{ "name": "Top Hat", "stats": { "int": 80, "str": 40, "agi": 65 } }
```

Each is 0 to 100. One left out is 60, and a roster worm with no `stats` object has 60 in all three. Only a worm that is not in a folder team's roster has no stats and plays as stock: stock health, the whole turn's reach, full planning.

A roster's stats are normalized: they always add up to 60% of the most its worms could have (180 a worm, so 720 for four worms). A roster over or under that has every stat scaled by the same factor, up or down, and the log says so. When scaling up, a stat stops at 100 and what it could not take goes to the others. So the numbers in a roster are shares of a fixed budget: what counts is how they compare with each other.

- `str` (strength), for every worm, players' too (`stats.lua` in the pack `mods/ai`): starting health is the scheme's times 1 to 1.5 (100 to 150 in a normal scheme), and the speed a blast or hit throws the worm with is cut by up to half (`M.health_bonus`, `M.knock_resist`).
- `agi` (agility): `nav.reach` without `seconds` plans with half the time left at 0 and all of it at 100, so a clumsy worm gets to less ground and air. It is also the skill for throws (the grenade), melee weapons and the jet pack.
- `int` (intelligence): the skill for every other weapon.
- A skill is the chance, each turn, that the worm plans at its best with weapons of that kind (`profiles.of(worm, "int" | "agi")`: the `sharp` profile, else `dim`; at 0 never, at 100 always). The brain keeps the two draws as `turn.profile` and `turn.agile`, and an action's settings say `skill = "agi"` when it goes by agility.

## Bombing runs

A flight that lets a weapon go on the way has to end within the retreat time the drop starts. A reach with a drop point plans for that:

```lua
local reach = nav.reach(worm, { drop_at = { x = enemy.x, y = enemy.y - 60 } })
if reach.drop then                           -- nil: reach.drop_problem is "blocked" or "out_of_range"
  local spot = pick(reach.air:spots())       -- everywhere the worm can still get to after the drop
  move = reach.air:move_to(spot)
end

-- each frame
if move.at_drop and not dropped then dropped = ai.use(worm, "dynamite") end
```

- `reach.drop` is the flight to the point: `{x, y, frames, fuel, retreat_frames}`. That part is held against the fuel and the turn time.
- `reach.air` then holds every spot reached from the point by flying on and by ground moves after landing, within 60% of the retreat time and with no fuel counted. Unlike a plain reach it includes ground the worm could have walked to. A spot's `frames` count from the start of the move.
- The move flies through the point (it will not cut the corner) and goes on to the spot. Letting the weapon go is left to the script; `ai.use` passes the time check there because the plan left room for it.
- How far the spot is from the blast is for the script to score: the reach only says what is in time.
- `drop_at` must be air a worm fits in (`"blocked"` otherwise), so try a few heights above a target.

## The turn machine

`mods/ai/brain.lua` (started with `wkai=brain`) runs a worm's turn as a hierarchical state machine, polled once a frame. `hsm.lua` is the machine itself: states with `parent`, `initial`, `enter`, `update` and `exit`; `update` runs from the outermost state inward and may return the name of the state to go to.

```
turn
  await_ready            the worm rests and nav.ready() is true, then a pause of 1 to 2 seconds
  planning               picks an action, which builds the states inside execute
  execute
    jetpack_attack       approach -> drop -> retreat
    jetpack              fly
  finish                 logs the outcome; skips the go unless retreat is running
```

Planning:

1. Lists the actions the worm can use (`action.usable(turn)`) with the worm's preference for each, most preferred first. Preferences are in `M.preferences`, from 0 to 1; `M.preference(worm, action)` is the place to give worms their own.
2. Evaluates them in that order, one step a frame. `evaluate()` is called each frame until it returns a number, so an evaluator with more work than fits a frame returns nil and goes on at the next call (the shooter actions rate one firing spot a frame). `action.evaluator(turn)` makes an evaluator; `evaluator:evaluate()` returns a score from 0 to 1 and keeps the best plan it found in `evaluator.plan`.
3. A choice's score is preference times evaluation. Since an evaluation is at most 1, evaluating stops as soon as the next preference is no higher than the best score so far.
4. The winner's `evaluator:build()` returns `{initial, states}` made from its plan. They go inside `execute` under the action's name and the machine enters them.

- An action is one module (`action_<name>.lua`). Its plan holds whatever it needs for the turn: its target, its reach, its spot. To add one, write the module, add it to `M.actions` and give it a preference.
- Every action's states run as move, pause, use the weapon, pause, retreat, so a turn reads like a person's. `pause.lua` holds the lengths, random within a range (`wa.random`) and in frames; `pause.enabled = false` switches them off.
- `crates` (preference 0.95): walks to a crate and then plans the rest of the turn again. The target is the reachable spot nearest the crate, on the crate's own ground when there is any, within 22 px across and 24 px up or down (the game collects within 32 px on each axis). Health crates are worth most, and a long walk costs up to half the value. A crate still moving is left alone, and one walked at twice without being collected is given up for the turn (`crate_missed` repro record). `-Ai brain-crates` puts two crates within each worm's reach and uses nothing else, with `CRATE PASS|FAIL` lines.
- `advance`: the least preferred action, for a worm with nothing better to do: it walks nearer to an enemy (on at most 45% of the time left, no nearer than 90 px, preferring a spot an enemy is seen from) and the rest of the turn is planned again from there, once a turn.
- The shooter actions charge their shot: `ai.use(..., {power =, charge = true})` holds the fire key until the game's power bar has filled to the power wanted (about 0.013 a frame, so 75 frames for a full bar), and `ai.is_using()` is true while it is held.
- `tunnel`: the last resort, below `advance`: the worm takes the nearest enemy, looks at the floor round it (a reach from standing room beside it) and takes the spot of that floor nearest to itself as the goal. It walks to a spot of its own ground reach and digs from there with the blow torch: up to 60 reachable spots nearest the goal are rated, 4 a frame, and the dig whose end comes nearest the goal wins. A dig is planned with `ai.torch(from, { facing =, aim =, run = })`, the game's own torch rule run on a copy of the land: it returns `frames`, the end `x`/`y`, the `run` across, why it stops (`stop`: `time`, `length`, `blocked`, `no_floor`), the `fall` to where the worm then rests (-1 = nothing under it) and a `trail` of points. The rule: each frame the worm moves 0.54 px across and 0.432 px times the sine of the torch's angle down (the angle is a third again as steep as the aim's, in coarse steps), a shape 42 px square is cut out of the land in front, and the torch goes out when the worm does not fit there or no floor is left within 6 px under it, else after 250 frames; the game starts from the worm's whole pixel. So a worm on a thin floor or a narrow pillar loses its footing with the first cut and the torch is out at once: such spots give no dig. The trail is kept 30 px from every oil drum and from team mates (36 px from one in front, as the flame reaches ahead of the worm; 22 px otherwise); a dig that would come too near is cut short. A dig that ends in a drop is taken only when the worm lands within 100 px on ground that is not wet or a hazard. A dig must go through land: `wall` in the result is the part of the run where the worm moved to where land stood before the cut (`cut` is the land pixels removed), and a dig with under 12 px of it, or under a fifth of its run, is refused as open ground. Momentum: a worm that dug in its last turn and still stands within 40 px of that dig's end is part way through the land, and carrying the tunnel on is worth 1 (so it beats a teleport, a drill or a flight for cover, though not a shot); when no dig from there ends nearer the goal it digs on the way it was heading, on its old slope or flatter. A dig that comes out the far side ends this. A dig is worth 0.15 to 0.5 by how much nearer the goal it ends (full at 100 px), so a few pixels toward a far enemy leave room for the actions below it. When no spot gives a dig, the note names the commonest reason. `ai.is_digging(worm)` and `ai.stop_digging(worm)` watch and end the dig; the turn clock stands still meanwhile. `-Ai torchtest` lights the torch each turn and compares every frame with the model (19 digs recorded, none off). A tunnel is a plan over several turns (`M.plans`): the worm keeps the enemy it set out for while it stands where its last dig ended, that enemy lives and has stayed within 60 px, and no other enemy is at half the distance; a dig from the tunnel's end is rated 1 and needs only 3 px of gain. A spot is only dug from when the torch can get to the goal from it (`in_reach`: the steepest climb or descent, rise 0.36, must arrive within 15 px under or 40 px over the goal; reasons `above`, `below`), and a dig that ends short must leave the goal in reach too (`astray`). The gain is the real distance closed; coming out the far side only ranks digs. `wall` counts frames where land stood 4 px or more above the worm's feet before the dig. Every worm keeps the dig from team mates, dim ones too, and from mines as from oil drums. How long the torch and the drill run is read from the match's weapon records (`ai.dig_frames("blow_torch"|"pneumatic_drill")`, 250 frames in the usual game); the torch model and both actions use it.
- `drill` (preference 0.19): for an enemy at least 40 px below the worm. Up to 40 reachable spots nearest the enemy's column are rated, 4 a frame; the shaft goes straight down the worm's column to the enemy's level, 150 px of land at most, and ends 12 px short of where it would break through into open air, unless ground that is not wet or a hazard lies within 30 px under the hole. It keeps 24 px to the side of the enemy and 30 px from oil drums. Measured with `drilltest.lua`: the pneumatic drill takes the worm down about 0.65 px a frame for 250 frames at most, the turn clock stands still, the worm falls through open air and drills on where it lands, fire pressed again stops it and the turn ends with no retreat time. The enemy must be below in direction, not only lower: no further across than it is down (`across_share`), from the worm and from the spot drilled at. A shaft is worth 0.15 to 0.5 by the distance it closes.
- `magic_bullet`, `homing_missile`, `homing_pigeon` (preferences 0.88, 0.86, 0.84, just under the grenade): settings for `shooter.lua` with `homing = true`. A firing spot is rated by `ai.homing_shot` with the marker on the enemy; the worm walks there, places the marker with `ai.target`, waits a moment as a player would and fires. `-Ai brain-homing` uses only these three, restocks them each turn and tries a different one first each turn (`-Ai brain-bullet`: the magic bullet alone); like every mode limited to one kind of weapon they keep the moves in `M.reposition` (jet pack, walk nearer, teleport) so a worm with no shot does not sit still; `-Ai homingtest` fires one a turn and compares every frame of the flight with the model.
- `teleport` (preference 0.1): for a worm with no shot, no walk nearer and no dig. Standing spots are looked for under a 16 px grid over the whole map, a part a frame, and rated for cover from the enemies (`scoring.lua`), height and firm ground (`M.weights`), which together count up to `place_top` = 0.6; a place with no way out on foot keeps 0.4 of that. A place that collects a crate scores the crate's value instead (`M.crate_values`: health 0.95, weapon 0.8, utility 0.75), so any crate beats any plain place and the place only decides between crates. The game does not teleport a worm into a crate, so the places tried are the ground 20 and 26 px beside it (collected on arrival, within `grab_x`/`grab_y`), and with no ground there the air 28 px above it, from where the worm falls onto it; a refused place gives way to the next best by a crate. The worm goes when the best place beats where it stands by 0.05. `-Ai brain-teleport` hands out a teleport, keeps a health and a weapon crate on the map and uses nothing else.
- Telemetry: `telemetry.lua` logs `TELEMETRY` lines for each of the brain's turns (action, outcome, distance travelled, weapons used, and at the next turn what it did to the worms' health and the crates). `python tools/telemetry.py add [log] --map <name>` stores a match, `report [--turns]` prints match history, distance per worm, weapon use, skipped turns and turns with no effect.
- `blast` (preference 0.08): the bazooka as a digging tool, for a worm with no shot, no walk nearer and no torch or drill that helps. It is the shooter with other rules for what a shot is worth: the shell must go off at least 40 px nearer to the enemy than the firing spot is, the worm and its team keep 100 px from the blast (so the worm first walks to a spot far enough back), and only ground spots are used. With these three a turn should not end idle while the worm has any of the tools. `-Ai brain-dig` uses only `advance`, `tunnel`, `drill`, `blast` and `clear` and hands out a drill each turn.
- `ledge_drop` (preference 0.82, `action_ledge_drop.lua`): walk to a ledge and let dynamite or a mine go over it. `ai.drop(from, { weapon = "dynamite"|"mine", facing =, path = })` flies the thing as the game does and returns `{x, y, frames, rests, lost, bounces, path}` (`lost` = into the water or off the map). Measured with `droptest.lua` (`-Ai droptest`): a weapon let go by a standing worm starts at the worm's place with 1.2 px a frame, 54 degrees up to the side it faces whatever its aim, has the grenade's 7 by 5 mask, keeps 0.6 of its speed off a wall and none along a floor, and 0.3 off a floor (dynamite) or 0.6 (mine); 21 of 21 recorded drops matched the model on every frame. Every ledge of the ground reach is tried with each weapon, 4 ledges a frame: the blast's toll on enemies (the game's falloff, a bonus for a kill), less 1.5 times the team mates' and twice the worm's own at the best retreat spot, must come to 20 or more; a mine must lie within 35 px of an enemy; a worm that looks leaves a drop that lies within 110 px of an oil drum or a mine. Before letting go the drop is flown again from where the worm stands and given up when it ends over 25 px from the plan. `-Ai brain-ledge` keeps both weapons in stock and uses nothing else.
- `close` (preference 0.75, `action_close.lua`): an attack on an enemy the worm can walk right up to, with the baseball bat (8 to 26 px across), fire punch (8 to 20), dragon ball (8 to 40) or the uzi (30 to 90 px along a clear line; one fired at 24 px hurt its shooter), so a worm too near for anything that explodes still has an attack. Measured with `meleetest.lua`: each of the first three takes 30 health, the uzi 15 to 50. Spots of the ground reach within 110 px of an enemy are rated 12 a frame; the enemy must be level with the worm for the first three and in sight from its own end (`nav.sees(enemy, spot)`: the enemy's body is in the land), no team mate within 30 px of it or 25 px of the uzi's line, no drum or mine within 45 px; worth 0.6, or 1 when it takes all the enemy has left. `closetest.lua` (`-Ai closetest`) puts an enemy 16 to 100 px off each turn; `-Ai brain-melee` uses only this action. The torch keeps its digs as far from enemies as from team mates. A worm with a jet pack and nothing at all to fly to leaves a `jetpack_nothing` record, and `action_jetpack.lua` then tries up to 6 places of its ground reach as take-offs (one a frame): it walks to the best and the turn is planned again from there, once a turn. A flight itself may start up to 16 px to the side when land is over the worm (`SideTakeoff` in wkNav's `air.cpp`); `walltest.lua` (`-Ai walltest`) puts the worm under a roof each turn and flies from there. `shooter.lua` fires nothing while another worm's body overlaps the shooter (reason `crowded`): a homing missile fired with a team mate on the same pixel went off in the firing frame.
- `clear` (preference 0.07, the very last): a gun as a digging tool, for a worm shut in with none of the above. The worm stays where it is and fires the widest gun it has (minigun, shotgun, uzi, handgun) at the land between it and the nearest enemy: one use opens a channel some 25 to 40 px deep (about 16 px high for the uzi, 30 for the minigun, 40 for two shotgun shots) and costs the shooter nothing as long as the land is far enough off (20 px, 30 for the shotgun: nearer shots cost 2 to 25 health). The aim at the enemy is tried first, then aims up to a quarter turn off it; a line within 45 px of an oil drum or 40 px of a team mate is not used. `-Ai brain-clear` leaves each worm one gun a turn and uses nothing else but the moves; `-Ai uzitest` measures what each gun removes.
- A failed move does not end the turn by itself (`recover.lua`): an action's states return `recover.failed(turn, name, text, move)`. With no weapon used, more than 5 s on the clock and fewer than 3 such plans this turn, the action is given up for the turn and the turn is planned again from `await_ready`; otherwise the state `fall_back` walks the worm to the best cover it can still reach in 80% of the time left, then the turn ends. A move that ended as `hurt` or `turn_over` just ends the turn. Used by the jet pack actions, the shooter's walk to its firing spot and the walks to a tunnel or drill spot.
- Crates under a worm: the game collects crates only for a worm that has had an input, so a worm that comes down on a crate (by parachute, drop or flight) rests on it, higher than any ground in the nav data. `ai.collect(worm)` marks the worm with the turn as having had input; the brain calls it on entering `await_ready`, and a move does the same before it plans again and before a jet pack take-off, then waits for the worm to settle on the ground. `-Ai perchtest` drops a worm onto a crate each turn and checks that it is collected.
- `jetpack_attack`: for the nearest enemies, a reach through a drop point above each and the best retreat spot outside the blast, then one move with `hold_at_drop`: the worm hovers over the target until it has no sideways speed (dynamite keeps the worm's speed when let go), drops, and flies on. Its evaluation is half for the attack and half the retreat spot's score. A worm whose profile minds friendly fire leaves out an enemy with a team mate within 170 px (`ally_clear`); a dim worm does not look.
- `bazooka` and `grenade` (both made by `shooter.lua`): a firing spot with a shot at one of the nearest enemies, looked for among the spots the worm can walk and jump to and, only when none of those gives a shot, among the spots it can fly to; then go there, work the shot out again from where the worm stands, fire, and once the retreat time runs walk to the best scoring spot it allows. The evaluation is 0.6 for how near the target the shot goes off plus 0.4 times the retreat spot's score.
- `jetpack`: flies to the best scoring spot. Its evaluation is how much better that spot is than where the worm stands, and 0 under a margin.
- `scoring.lua` rates a spot from 0 to 1: a quarter for distance from the nearest enemy up to a cap, three quarters for a spot no enemy has a straight line to. A spot within 60 px of an oil drum then loses up to half its score, the nearer the more (`scoring.drum_danger`, from `nav.obstacle_near`). It is a starting point, meant to be replaced. Dangerous ledges (`scoring.ledge_danger`, from `nav.ledge_near`): a spot within 60 px of the edge of a fall that hurts or a drop into the water loses up to 0.8 of its score, the nearer the more, and ground that slopes down to the ledge counts as nearer (up to 0.6 of the distance at 45 degrees); a fall counts 0.8 of a water drop. When every spot offered is at least half that risky, `scoring.best` takes the one furthest from a ledge whatever else it is worth. A turn that ends by such a ledge logs `ends x,y by a dangerous ledge`. Mines count as oil drums there and wherever drums are looked at (`scoring.explosives`, `scoring.explosive_near`): shot rating, tunnel, drill, clear and the jet pack attack. Blast reach is the game's: health is lost out to 2 * (damage + 2) px from an explosion (0x4FF390), so `keep_clear` is 102 for bazooka, grenade and homing missile (damage 50), 152 for the pigeon and dynamite (75) and 202 for the magic bullet (100). The jet pack attack leaves a target with an oil drum within 110 px, counts a mine there as a second blast for team mates and the retreat spot, and a retreat that fails after the drop is still a passed turn with the failure in its note. A spot within 100 px of a living team mate loses up to 0.6 of its score (`crowd_danger`), so one blast does not hurt two. Ground that runs on down to the water counts as a water ledge. `advance` counts the worst of these dangers as up to 200 px further and does not walk to a spot with danger 0.5 or more unless the worm stands as badly. `tunnel` starts no dig within 90 px of a team mate at the end of its own unfinished tunnel.
- Log lines start with `BRAIN`: each evaluation as `preference x evaluation = score`, what was not evaluated, each change of state, and one `BRAIN turn N PASS|FAIL|IDLE` line per turn.

## Visibility

```lua
nav.sees(from, to)                                  -- one line of sight
local seen = nav.visible(target, eyes, { step = 4, by = false })
```

- `target` is a reach (its ground set), a set, an area, a span, a spot, or a list of those.
- `eyes` is one worm or a list of worms.
- `step` is how many columns apart positions are tested. `by = true` records every eye that sees a span, instead of stopping at the first.
- Sight is a clear straight line between two worm positions. Other worms and oil drums block it. It says nothing about whether a weapon can hit along it.

| Call | Returns |
| --- | --- |
| `seen:spans()` | `{platform, area, x0, x1, y0, y1, frames, seen, by}`. |
| `seen:exposed()` / `seen:hidden()` | Only the spans of that kind. |
| `seen:fraction()` | Share of the target's columns in view, 0 to 1. |
| `seen:at(pos)` | True or false, nil when the position is not part of the target. |

## Build

- Build the engine first (`cargo build --release -p wk-lua --target i686-pc-windows-msvc`): `build.ps1` reads the exports of that `wkLua.dll` to make the import library it links against.
- `build.ps1` builds `build\wkAI.dll`; `-Deploy` also copies it beside `WA.exe`. The pack is installed like any other pack.
- It compiles wkNav's `nav.cpp`, `air.cpp` and `sight.cpp` into itself and reads wkNav's data through `wkNav_Acquire`. Rebuild both modules together when those sources change; a mismatch is reported as a script error.
- The Lua 5.4.7 headers are in `lua\` (MIT licence).
- The module's own log is `wkAI.log` beside `WA.exe`; what a pack logs goes to `wkLua.log`.

## Limits

- Addresses are for WA 3.8.1 only.
- `reach:has_air()` does not look at the worm's weapons yet.
- Planning a shot takes time, spread over frames: a turn's planning has taken up to 55 frames, and the heaviest single frame (one firing spot for the grenade) about 55 ms.
- The list of weapons allowed in flight is our own; only dynamite has been tried in the game.
- A jump now and then bounces off land the plan called clear; the move then plans again from where the worm came down, and does not use the drop or jump that went wrong again in that move. Jumps are planned with a pixel to spare on either side while the worm is clear of the ground.
- A flight that goes wrong is not planned again in the air: the worm comes down and goes on by ground if a way is left.
- Not safe for network play: the navigation data is built on a worker thread, so two machines need not answer alike.

## Repro records

When something goes wrong in a match, the module keeps what is needed to look at it afterwards: the land and the positions involved. Records are on in a wkTest launch, or with `"ai": { "repro": 1 }` in `User\settings.json`.

- Each record is one line of `wkAI\repro\repro.jsonl` beside `WA.exe`: the run of the game, a number, the frame, a kind, the land file, the map's size, water level, hazard zones and stamped obstacles (`[kind, x, y, worm id, left, top, right, bottom]`, kind 18 a worm and 30 an oil drum), and the data as JSON.
- The land is the navigation data's own, with the other worms and oil drums stamped in, saved once per distinct land as `land-<hash>.grid`: five integers (width, height, stride, bits per pixel = 1, water level) and the rows, the layout wkNav's `navtest` reads.
- The module records failed moves (`move_failed`) and moves that had to plan again (`move_replan`) by itself, with the worm's place, the reason, the step, the whole plan and what the game has for the worm at that moment (`worm`: turn flag, facing, left and right keys, speed, weapon, exact position; `seconds_left`; `still`), to tell a worm that cannot act from one that is blocked.
- A jump that lands away from its plan is kept as a `jump` record (every jump with `wkjumps=1` on the command line): the link, where the worm ended, `trail` (x, y, speed in 16.16 and the state for each frame from the jump key on), and the gravity, jump speeds and worm mask the plan used. These records are how the jump check was fitted to the game.
- A flight that fails is kept as a `flight_failed` record: the path's corners and `trail` (x, y, leg, fuel and state every `every` frames).
- Walking sends the game's own walk message each frame as well as holding the key: the game only collects crates for a worm that has had an input message, and a crate blocks the walk until it is collected.
- Shots treat crates and mines as solid, and a shell is flown 2 px fatter than its mask on every side.
- A pack adds its own with `ai.repro(kind, data)`: `data` is a table, written as JSON, in which a worm becomes its position and id. The pack `mods/ai` records failed turns (`brain_fail`), turns that found nothing to do for a reason worth a look (`brain_idle`) and shots that went off far from their plan (`shot_off`, with the land as it was when the shot was fired, the model's flight and the real one; the viewer draws them as yellow and light blue dots).
- `tools\repro.py list` lists the last run's records, `show <n>` prints one and draws the land round its positions (`--at x,y[,r]` for a close look at one place), `grid <n>` gives the land file and `clear` deletes everything.
