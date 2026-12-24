# WormsCore

Modules and packs for Worms Armageddon 3.8.1 (Steam), built on [WormKit](https://worms2d.info/WormKit) and the [WormForge engine](https://github.com/ropahektic/WormForge-engine). The addresses in the C++ modules are for WA.exe 3.8.1 only.

## What is here

| Folder | What it is |
| --- | --- |
| `wkMenuScale/` | Shows the menus in a window the size of the match window and keeps the window where it was left. |
| `wkZoom/` | Match zoom on the mouse wheel, with exports for other modules. |
| `wkHud/` | A hook point on each in-match UI piece, a fixed-size HUD under zoom and an own HUD font. |
| `wkNav/` | Navigation data for the level: ground, links (step, drop, jump, backflip), air mesh, sight, with a debug overlay. |
| `wkAI/` | Gives WormForge packs the navigation data, moves, weapon use and shot solving as the Lua tables `nav` and `ai`. |
| `wkTest/` | Starts the game straight into a test match. |
| `mods/ai/` | The AI pack: a turn as a state machine that picks between weapon actions. |
| `mods/starter/` | A smoke test pack. |
| `navigation/` | Notes on the stock CPU's navigation, the jet pack and the plans. |
| `patches/` | The native bridge patch for the WormForge engine. |
| `tools/` | Helpers for poking at the running game and at `WA.exe`. |

Each module has a `README.md` of its own. `StyleGuide.md` is the code style.

## Building

Needs Visual Studio (C++, x86), Rust with the `i686-pc-windows-msvc` target, and PowerShell. The scripts read the game folder from `config.json`: copy `config.example.json` to that name and set `game_dir` (`-GameDir` on a script overrides it).

1. Clone the engine into `WormForge-engine/` and apply the native bridge (made against commit `adb607b`):
   ```
   git clone https://github.com/ropahektic/WormForge-engine
   git -C WormForge-engine apply ../patches/wormforge-native-bridge.patch
   ```
2. `.\deploy.ps1 -Build` builds `wkLua.dll` and installs it with the packs.
3. `.\<module>\build.ps1 -Deploy` builds and installs a module. Build `wkNav` before `wkAI`, and the engine before both.
4. `.\wkTest\run.ps1 -Scenario ai -Ai brain` starts a match played by the AI pack on both sides.

The Python tools want `pefile` and `capstone` in `tools/pylib` (`pip install --target tools/pylib pefile capstone`).

## The engine patch

`wkAI` needs a `wkLua.dll` that lets another module add tables to the packs' Lua. The patch adds that: `wkLua_RegisterNative(name, api_version, open)`, the Lua C API exported from the DLL, and `[requires] native = { ... }` in a pack's `mod.toml`. On a stock `wkLua.dll` `wkAI.dll` does not load; the other modules do not need the engine at all.
