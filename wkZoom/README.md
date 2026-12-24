# wkZoom

A WormKit module for Worms Armageddon 3.8.1 that adds zoom to a match. The mouse wheel zooms in and out, and other modules can drive the zoom through exported functions.

## How it works

- At match start it makes WA allocate the match picture larger than the window.
- Zooming changes the size WA draws at: smaller to zoom in, larger to zoom out. The used part is stretched to the window when the frame is shown.
- A requested zoom is clamped to the match's range and eased in over a few frames.
- Input and drawing are separate: the wheel only calls the same functions other modules use.

## Using it from another module

Find the exports with `GetProcAddress` (see `src/wkZoom.h`):

- `wkZoom_Set`, `wkZoom_Get`, `wkZoom_Step`, `wkZoom_Range`, `wkZoom_ViewSize`, `wkZoom_Active` control and read the zoom.
- `wkZoom_GetFrame` gives the window size and the size WA is drawing at this frame.
- `wkZoom_SetOverlay` registers a callback that draws at window size over the stretched picture. One overlay at a time.

## Build and settings

- `build.ps1` builds `build\wkZoom.dll`; `-Deploy` also copies it beside `WA.exe`.
- Log: `wkZoom.log` beside `WA.exe`.
- Settings, under `"zoom"` in `User\settings.json` beside `WA.exe` (`{ "zoom": { "out_percent": 300 } }`):
  - `off` = 1 turns the module off.
  - `out_percent`, 100 to 400 (default 200), sets how far out the zoom goes.

## Limits

- Windowed mode with the Direct3D 9 renderer only.
- Addresses are for WA 3.8.1 only.
