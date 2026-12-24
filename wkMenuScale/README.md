# wkMenuScale

A WormKit module for Worms Armageddon 3.8.1 for windowed mode. It shows the 640x480 menus in a window the size of the match window, and keeps the window where the player left it.

## What it does

- **Menu scaling:** the menus fill the window at the match resolution, unfiltered, with the 4:3 shape kept and black bars at the sides.
- **Window position:** WA centres its window every time it places it. The module puts it back at the saved spot, and saves the spot when the player drags the window, in the menus or in a match.

## How it works

- It hooks the window placement calls (`SetWindowPos`, `MoveWindow`, `SetWindowPlacement`) and the Direct3D 9 presentation of the menu picture.
- Mouse coordinates are converted back to the 640x480 menu space, so the menus behave as before.
- The position is the client area's top left corner, stored in `User\settings.json` beside `WA.exe` as `{ "window": { "x": .., "y": .. } }`. Other entries in the file are kept.
- No entry, or a spot that is off every screen, leaves WA's centring in place.
- It does not depend on any other module.

## Build and settings

- `build.ps1` builds `build\wkMenuScale.dll`; `-Deploy` also copies it beside `WA.exe`.
- Log: `wkMenuScale.log` beside `WA.exe`.
- Registry: DWORD `WkMenuScale` under `HKCU\Software\Team17SoftwareLTD\WormsArmageddon\Options`: absent or 0 = fill the window, 1 = off, 2 = whole-number scale factors only.

## Limits

- Windowed mode only.
- A one-frame flicker of the small menu window can show when leaving a match.
