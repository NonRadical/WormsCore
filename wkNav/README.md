# wkNav

A WormKit module for Worms Armageddon 3.8.1 that builds navigation data for the level: where a worm can stand, how it gets from one place to another on foot, and where a jet pack can take it. It only reads the game. It changes nothing in the match.

## What it gives

- **Cells:** for every pixel, whether a worm fits there, can stand there, is too near the water or is in a hazard zone. The cells go on for 32 rows above the map (`FMap::Sky`), open air unless an obstacle stands there, so land that touches the top of the map can be stood on.
- **Platforms:** runs of standing positions a worm can walk along both ways.
- **Ledges:** every platform end with no ground to step onto (`FMap::Ledges`, `FLedge`): a drop that costs no health, a fall that does, or a fall into the water or off the map (`ELedge`), with where a worm stepping off comes to rest. `FMap::NearLedge` finds the nearest one that hurts or drowns from a standing position. A parachute link is made from any of them, the water ones included, when the wind carries the worm onto usable ground.
- **Links:** one-way moves between platforms: step, drop, jump, high jump, backflip, drops high enough to hurt (`ELinkKind::LethalFall`) and the same drops taken under a parachute (`ELinkKind::Parachute`, landing where the wind carries the worm; `FMap::SetWind` makes them again for a new wind).
- **Edges and areas:** platforms simplified into straight stretches, and groups of platforms a worm can move between both ways. These are for decision making; moves are always checked on the cells.
- **Air mesh:** the space a flying worm fits in, cut into rectangles with portals between them.
- **Queries:** `Nav::Reach` (ground), `Nav::Fly` and `Nav::FlyPath` (jet pack; a flight takes off straight up to the first clear air, or up to 16 px to the side when land is over the worm), `Nav::Access` (both, as lists of areas with cost and arrival time).
- **Sight:** `Nav::Sees` (is the straight line between two worm positions free of land) and `Nav::Exposure` (which parts of a worm's reachable ground enemies can see).

## How it works

- The rules mirror the stock computer player's own search. The worm's collision mask, gravity and jump speeds are read from the game.
- A jump is flown the way the game moves a worm (`FMap::Sweep`: a pixel of the longer axis at a time, each step tested against the land), from the middle and the four corners of its starting pixel, since a worm stands anywhere within a pixel. It is only a link when all five come down within 3 px of each other with no land touched on the way. No jump ends on or against a stamped worm or oil drum.
- The data is rebuilt on a worker thread whenever the land or an obstacle changes. The air mesh recuts only the 64 px tiles a change can affect.
- Other worms and oil drums are obstacles, except the worm whose turn it is. Crates are ignored, since worms walk into them. Each obstacle is kept with its kind, position, worm id and box (`FWkNavObstacle`), and handed out with the data.
- Another worm is left out of the land only when its mask really overlaps the active worm's; one that merely stands close blocks the walk and is stamped. Mines are stamped as solid too. Crates are not: a worm collects them.
- Mines and flames are hazard zones: no link, jump or flight goes through one. A mine's zone is its whole trigger range.
- Ground near the water or in a hazard zone forms "wet" platforms: a worm can leave them, but nothing ends on them.
- Every move has a duration in frames, so a query can be limited by time. The default limit is the scheme's turn time.
- Drops that hurt and parachute drops are only used when the caller asks for them (`EDrops::Lethal`, `EDrops::Parachute`). `FMap::OverSafeDrop` says by how many pixels a drop is over the limit.
- Sight lines cross each air mesh rectangle in one step and only look at land pixels outside the mesh, so the answer is exact and long lines through open air are cheap.
- Jet pack fuel is an estimate from the path's shape, calibrated on test flights, not a flight simulation.

## Using it from another module

Find the exports with `GetProcAddress` (see `src/wkNav.h`):

- `wkNav_Request()` asks for the data to be kept built and returns 1 once it is current.
- `wkNav_PlanFlight(...)` returns a flight path in half pixels with the expected fuel and time.
- `wkNav_SetDebug(mode)` / `wkNav_GetDebug()` switch the overlay.
- `wkNav_Acquire(data)` / `wkNav_Release(handle)` hand out the data itself, for a module that compiles `nav.h`, `air.h` and `sight.h` into its own code (wkAI does).

`src/nav.h` and `src/air.h` have no dependency on the game and can be compiled into other code.

## Debug overlay

Needs the Direct3D 9 renderer. Switch with Ctrl+Shift+N in a match.

| Mode | Shows |
| --- | --- |
| 0 | Nothing. |
| 1 | Standing positions, edges coloured by area, drops, hazard zones, and what the active worm can reach within its turn. |
| 2 | Also every jump link. |
| 3 | Also the outline of the air a flying worm fits in (yellow) and the active worm's jet pack reach. |
| 4 | Also the air mesh's portals (thin blue): the borders between its rectangles, which flights are searched across. |
| 5 | Only the ground the active worm can get to: green where an enemy worm sees it, red where none does. White dots mark the enemies. |

Colours for the active worm: green = walk, yellow = needs a drop, orange = needs a jump, magenta = jet pack only. Red drop lines are drops that hurt.

## Build and test

- `build.ps1` builds `build\wkNav.dll`; `-Deploy` also copies it beside `WA.exe`.
- `build.ps1 -Test` also builds `build\navtest.exe`, which checks the data offline against plain per-pixel computations: `navtest test\grid1.bin out.bmp [x y [fuel]]`.
- Log: `wkNav.log` beside `WA.exe`.
- Setting: `"nav": { "debug": n }` in `User\settings.json` beside `WA.exe` sets the overlay mode at start.

## Limits

- Addresses are for WA 3.8.1 only.
- No ninja rope links yet.
- The ground data is rebuilt whole on each change.
- Do not hook `IDirect3DSwapChain9::Present`: the game crashes at start.
