# Plan: richer CPU navigation (jet pack, ninja rope, more)

Companion to `cpu-navigation.md`. Based on static reading of `WA.exe` 3.8.1; nothing below has been run yet.

## What the code review settled

- **Terrain is readable.** The landscape object holds a per-pixel collision grid (`landscape+0x914`, already mapped by WormForge), so a level abstraction can be built from the real mask and rebuilt after explosions.
- **The CPU plays through normal input.** Each tick the state machine writes one command code to `cpu+0xE0`; `0x54B2E0` turns it into the same input messages a player produces (`0x1E`/`0x1F` walk left/right, `0x20`/`0x21` aim, `0x22`/`0x23` face, `0x24` jump, `0x25` jump up, `0x26`/`0x27` fire and release, `0x2F`/`0x33` with a payload, likely weapon select and target). Rope and jet pack are steered with those same keys, so no new input path is needed. The meaning of each id is inferred from how the CPU uses it and needs confirming.
- **There are clean seams.** Reachability (`0x549650`, `0x5496D0`) returns a list of candidate spots plus routes; route following is one state (102, `0x54AE50`); weapon choice and aiming are separate states. We can replace "where can I get to and how" and keep the stock "what do I shoot".
- **The stock search cannot be stretched.** Its pixel-by-pixel recursion works because walking has one degree of freedom. Rope and jet pack have continuous controls, so the same approach would explode. An abstraction is needed, as you suspected.
- **It must stay deterministic.** The update notes show CPU moves are recomputed during replay, not recorded. A new planner has to give identical results on every machine and every playback: integer or fixed-point math only, no clock, no uninitialised memory.

## Proposed abstraction: three layers

1. **Clearance mask.** The collision grid inflated by the worm's collision box: one bit per pixel for "a worm fits here", plus "standable" (fits, solid directly below). Everything else derives from this, and it is cheap to rebuild for a dirty rectangle.
2. **Platforms.** Runs of standable pixels joined where a worm can walk between them (step height within the walk limit). Each platform is a polyline with a length, slope and exposure. These are the graph nodes, sampled every few pixels where links attach.
3. **Links.** Directed edges between platform points, one type per movement skill, each with a cost (time, fuel or ammo, fall risk, hazard exposure) and the data its controller needs:
   - walk (implicit along a platform), fall, jump and backflip: same rules as stock, so results can be compared with the stock search;
   - jet pack: a flight corridor found by a search over a coarse free-space grid (about 8 px cells with a clearance value), limited by fuel;
   - rope: anchor point on reachable solid above, with swing or climb parameters;
   - later: parachute, bungee, teleport, girder as a bridge.

Planning is then a shortest-path search over platforms and links, limited by turn time and the team's actual utility ammo. Its output is fed back to the stock code in the candidate format it already expects, with our own route records for the new link types.

## Module

A new standalone `wkNav.dll` (C++, same style as `wkZoom` and `wkHud`), leaving `wkLua.dll` untouched. Lua cannot do this: WormForge exposes terrain queries but no hook into CPU planning or input. The planner API should be input-independent and exported, like `wkZoom`, so other tools can ask "route from A to B" (useful for the CPU vs CPU framing idea too).

## Phases

Each phase ends with something visible and checkable.

0. **Spikes (short, de-risking).**
   - Confirm the input message ids by logging a human turn.
   - Read the jet pack and rope handlers in the worm code to get their real physics (thrust, fuel drain, rope length, swing, wrap rules).
   - Prove determinism handling: play a CPU match with a no-op hook installed, replay it, confirm no desync.
   - Check how a CPU team selects a utility today, if it ever does.
1. **Clearance mask and platforms, with a debug overlay** drawn in the match (platform polylines, standable pixels). Rebuild on terrain change. Judge by eye on several maps, including caverns and after explosions.
2. **Walk, fall and jump links plus the planner.** Differential test against the stock search: same start, compare reachable spots. This validates the abstraction before anything new depends on it.
3. **Take over route following** for stock link types (hook state 102). Goal is parity: CPU plays as before, driven by our routes. Keep a switch in `User\settings.json` to fall back to stock.
4. **Jet pack.** Simplest new skill: simple physics, fuel as the budget, forgiving control. Closed-loop controller that steers toward the corridor and replans on drift.
5. **Ninja rope, in stages:** straight climb and descend, then one swing to a landing, then chained swings. Each stage is a link type with its own controller. This is the hard part and should not block the rest.
6. **Remaining utilities** (parachute after a planned drop, bungee, teleport, girder), and tuning by CPU skill level (lower levels get fewer link types and sloppier control).

## Risks and open questions

- **Rope physics.** Predicting a swing well enough to plan it may need a faithful copy of WA's rope code. Fallback: plan only conservative rope moves and rely on closed-loop control and replanning.
- **Stock assumptions.** The shot evaluator and the after-firing retreat assume a walking worm. Routes that end mid-air or far away may need those states adjusted, not only the search.
- **Turn time.** Stock CPU ignores travel time beyond its limits. Long rope or jet pack routes need a time cost so the worm still gets its shot off.
- **Online and replays.** Any match played with the module needs the module to replay, and every peer simulating CPU teams would need it. Offline first; online is a separate decision.
- **Unverified readings.** Hazard objects, the candidate scorer and several states are still inferred, see `cpu-navigation.md`.

## Suggested first step

Phase 0 and phase 1 together: they are low risk, and the overlay will tell us quickly whether the platform abstraction matches how the maps actually play.

## Status

Phases 0 and 1 are done in `wkNav/` (see `wkNav/README.md`): cells, platforms, step/drop/jump links, reach query, edges, areas and the debug overlay. The cells match WA's collision test exactly (self check in `wkNav.log`). Not done: the planner, the CPU using any of it, hazards (mines, barrels), other worms as obstacles, rope links, and a simulated jet pack flight. Jet pack reach is in as an estimate on an air mesh (`air.h`: `Nav::FAirMesh`, `Nav::Fly`, `Nav::Access`; see `jetpack.md`), with tile by tile updates and overlay mode 3. The ground data is still rebuilt whole (about 25 ms). The data is built on a worker thread from a snapshot; a CPU hook will need a build that finishes inside the simulation tick, since CPU moves are recomputed on replay.
