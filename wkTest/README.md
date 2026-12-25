# wkTest

A WormKit module for Worms Armageddon 3.8.1 that starts the game straight into a test match and can run scripted checks in it. Without its command line argument it does nothing.

## Scenarios

- **`mixed`:** the quick game as it is, a player's team against a computer team, to see that AI packs leave the player's worms alone.
- **`cpu-vs-cpu`:** a quick game with the player's team handed to the computer.
- **`flight`:** nobody plays. The first worm is given a jet pack, asks wkNav for a flight and flies it. The result is one `RESULT PASS|FAIL: ...` line with frames, fuel used against the plan and the furthest distance from the path.
- **`ai`:** both teams are the computer's and nothing is flown: the worms are left to the AI pack that takes the stock computer's place (see `wkAI`). `-Ai name` is passed on as `wkai=name` for a pack to read with `ai.arg("wkai")`.

## Running

```powershell
.\run.ps1                                  # cpu-vs-cpu
.\run.ps1 -Scenario flight -Runs 8         # eight flights in one launch
.\run.ps1 -Scenario flight -To "650,471"   # a chosen landing
.\run.ps1 -Scenario ai -Ai movetest        # wkAI's move test
```

- `-Worms 1..8` sets how many worms each team has (the quick game's own number is 4).
- `-Jumps` (scenario `ai`) passes `wkjumps=1`: wkAI then keeps a `jump` repro record of every jump a move makes, not only the ones that land away from the plan.
- `-Level 1..5` sets the computer's level, `-NavDebug n` turns on wkNav's overlay, `-Keep` leaves the game open, `-Timeout s` is per result.
- For `flight` the script prints each result, closes the game and exits 0 only when every run passed.

## How it works

- The launcher passes `/nointro /wkargs wktest=<scenario> ...`.
- The module presses the front end buttons by posting their `WM_COMMAND` messages, so it needs no mouse or focus.
- The match setup is edited in a hook just before the match is created. New arrangements (teams, map, scheme, positions) go there as new scenarios.
- The flight is flown by setting the worm's key fields each frame in a hook on the worm input call: vertical take-off, braking for corners, falling through steep descents, lining up and sinking onto the landing.
- A worm that stops moving in flight tries to free itself, and the run fails as stuck after 6 tries.
- For several runs the module ends the match through the session's leave field and presses Quick Game again, about 7 seconds a run.

## Build

- `build.ps1` builds `build\wkTest.dll`; `-Deploy` also copies it beside `WA.exe`.
- Log: `wkTest.log` beside `WA.exe`.
- The `flight` scenario needs `wkNav.dll`.

## Limits

- Addresses are for WA 3.8.1 only.
- Only `flight` restarts matches.
