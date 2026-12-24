# How CPU worms navigate (WA 3.8.1)

Source: static disassembly of `WA.exe` 3.8.1 (addresses as linked at 0x400000) plus the game's update notes. Nothing here was checked in a running match, so items marked "likely" are readings of the code, not observations.

## Summary

A CPU worm does not steer toward a goal. At the start of its thinking it enumerates every spot it can reach by walking, falling and jumping, stores a replayable route to a sample of those spots, scores the spots (mostly by the shots available from them), then replays the route to the chosen spot as key presses. If the worm drifts off the route, it throws the plan away and thinks again.

Ropes, bungee, parachute and jet pack are not part of the search. Movement is walk, fall and two kinds of jump only.

## Where the code is

| Address | Role |
|---|---|
| `0x54B770` | CPU entity message handler (vtable at `0x669D58`) |
| `0x54AF90` | Per-tick state machine, 27 states (100 to 126) in `cpu+0xD4`, jump table at `0x54B274` |
| `0x548AB0` | State 123: planning |
| `0x549650`, `0x5496D0` | Start a reachability search from a position (main and secondary result set) |
| `0x5675A0` | Search entry point |
| `0x567030` | Recursive walk enumeration |
| `0x566C90` | Jump simulation (`0x566FB0`, `0x566FF0` are the two jump kinds) |
| `0x5668E0` | Record a reachable spot and its route |
| `0x566B50` | Hazard score of a spot |
| `0x54AEC0` | Begin following a stored route, then continue in a given state |
| `0x54AE50` (`0x54AB00`, `0x54AC90`) | State 102: route following |
| `0x549750` | Per-weapon shot evaluators (switch on weapon 1 to 54) |

## 1. Reachability search

Depth-first, starting at the worm's position and going both left and right.

- **Walk**: each step calls the game's own one-pixel walk routine (`0x500100`), so slopes and blocked steps behave exactly as for a player. Results: moved, blocked, or no ground.
- **Fall**: on "no ground" it scans straight down for ground. The fall is allowed only up to the distance at which fall speed stays under 8 px/frame (computed from gravity), so the CPU never plans a damaging drop. From the landing spot it continues in both directions.
- **Jump**: tried only where walking stopped (blocked, or the hazard limit below) and only if the ground is roughly flat (3 px walkable each way, height change of 4 px or less). Four jumps are tried: a 60 degree jump and an 80 degree jump, each forward and backward. The arc is simulated for up to 64 frames with the worm's real collision test; hitting something mid-air or coming down at 8 px/frame or more rejects it. A good landing continues the walk both ways.
- **Hazards**: every 4 steps it scores the spot by closeness to nearby hazard objects (within 56 px, likely mines and barrels). A branch stops when the score exceeds the score at the starting position, so the worm will not walk closer to danger than it already is.
- **Bounds**: nothing within 16 px of the water line; no revisiting a spot.
- **Limits**: 4096 visited spots, route depth 256, 128 recorded candidate spots, 8 KB of route data in total and 1 KB per route. The update notes' crash "CPU walk enumeration reached maximum search depth at a fall" is the depth-256 limit (`0x567341`).
- **Time slicing**: every 40 iterations the search yields and checks for an abort, so thinking is spread over frames.

Output: the start position plus every 16th newly explored spot becomes a candidate, each with a route. A route is a list of 5-byte records: x, y, action. Actions: +1/-1 walk right/left, 4 fall, +2/-2 the 60 degree jump, +3/-3 the 80 degree jump, 0 end. Runs of the same action closer than 16 px are merged.

## 2. Choosing where to go

State 123 runs the search, then picks a candidate:

- A candidate scorer (`0x549870`) picks a spot directly in some cases (likely crate collection or getting out of danger).
- Otherwise shots are evaluated from the candidates (`0x549470` calling the per-weapon evaluators) and the best spot and shot win. Thresholds on the score and on the team's skill value (`cpu+0xD0`), plus a private random generator, decide between acting now, thinking more, or giving up.
- A separate branch fires when the worm is close to the water line (likely a teleport or similar escape to higher ground).

The secondary search (`0x5496D0`) is called from the after-firing states of each weapon class, which is consistent with planning a retreat walk after the shot (likely).

## 3. Following the route

State 102 replays the route one record at a time. Each tick it writes one command into `cpu+0xE0`, which acts as the CPU's key press for that tick.

- **Walk**: hold left or right until within 5 px of the waypoint and past it by 3 px.
- **Jump**: press once, then wait for the worm to land within 5 px of the predicted landing.
- **Fall**: wait for the landing.
- **Failure**: more than 32 px off the route, or 50 ticks without arriving, counts as a failure and sends the CPU back to state 100 to plan again.
- **End**: at the final record it checks the worm can stand there and moves to the follow-up state (aim and fire, or end of turn).

## Known quirks (from the update notes)

- The CPU could walk through an area, jump back and walk through it again (fixed in 3.7).
- Shot checks follow a thin pixel path while real projectiles sweep a 7x5 box, so a CPU worm can bounce a grenade back onto itself at any skill level.

## Not established

- How skill level (CPU 1 to 5) changes movement, if at all. In the code read so far it only adds aiming error and gates decisions.
- Exactly which objects count as hazards, and what the candidate scorer rewards.
- The full meaning of each of the 27 states (aiming and firing states were only skimmed).
