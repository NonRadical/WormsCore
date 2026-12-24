# wkHud

A WormKit module for Worms Armageddon 3.8.1 that puts a hook point (a "site") on each piece of the in-match interface: timers, team bars, wind bar, worm labels, messages and so on. Each piece can be hidden, changed or replaced one at a time.

## What it gives

- **Sites:** every site can be hidden or given a callback that sees, and may change, the registers and arguments of WA's draw call.
- **Fixed-size HUD:** with wkZoom, chosen pieces are drawn at window scale over the zoomed picture, so zooming does not resize them.
- **Own HUD font:** text in the fixed-size layer is drawn from a font atlas instead of WA's baked glyphs.

## How it works

- A site is a call in `WA.exe`. They are listed in `src/sites.txt` (address, kind, name, status) and described in `MAP.md`.
- `gen_sites.py` checks the list against `WA.exe` and writes `src/sites.inc` and `MAP.md`. Run it after editing the list, before building.
- Sites marked `fix=<anchor>` in the list belong to the fixed-size layer. The anchor is a screen edge (`tl`, `tc`, `tr`, `bl`, `bc`, `br`), `world` or `entity`.
- WA bakes text into 8-bit bitmaps. For boxes in the fixed-size layer the module blanks WA's glyphs and draws the string itself, scaled to fit the box.
- The weapon panel, Escape menu and chat stay in the zoomed layer and keep WA's font, because their mouse handling uses the zoomed coordinates.

## Using it from another module

Find the exports with `GetProcAddress` (see `src/wkHud.h`): `wkHud_Count`, `wkHud_Name`, `wkHud_Kind`, `wkHud_Find`, `wkHud_SetHidden`, `wkHud_SetCallback`.

## Build and settings

- `build.ps1` builds `build\wkHud.dll`; `-Deploy` also copies it and the font beside `WA.exe`.
- `gen_font.py [ttf] [out]` exports an installed font to `font\hud.wkfont`. Without the file `wkHud.font` beside `WA.exe`, WA's own font is used.
- Log: `wkHud.log` beside `WA.exe`.
- Registry, under `HKCU\Software\Team17SoftwareLTD\WormsArmageddon\Options`:
  - DWORD `WkHudFixed`: 1 turns the fixed-size layer off, 2 forces it at normal zoom.
  - DWORD `WkHudLog` = 1 logs what each site draws, which is how to identify a site.

## Limits

- The fixed-size layer and the font need `wkZoom.dll` and the Direct3D 9 renderer.
- Addresses are for WA 3.8.1 only.
