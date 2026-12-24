//Interface of wkZoom.dll for other native modules.
//Find the functions with GetProcAddress.
#pragma once

#ifdef WKZOOM_BUILD
#define WKZOOM_API extern "C" __declspec(dllexport)
#else
#define WKZOOM_API extern "C" __declspec(dllimport)
#endif

struct IDirect3DDevice9;
struct IDirect3DSurface9;

//The match view right now: the window's size, and the size WA is drawing the frame at.
struct FWkZoomFrame {
    //1 while a match is running and its view can be zoomed.
    int bActive;
    //What the player sees.
    int WindowW, WindowH;
    //What WA draws, stretched to the window size when presented.
    int LogicalW, LogicalH;
};

enum class EWkZoomEvent : int {
    //The stretched frame is in the target, about to be shown: draw over it at window size.
    Draw,
    //The device is about to be reset: release everything created on it.
    Release,
};

//Target is null for EWkZoomEvent::Release.
//Runs on the game's thread.
typedef void (__cdecl* FWkZoomOverlay)(EWkZoomEvent Event, IDirect3DDevice9* Device, IDirect3DSurface9* Target, void* User);

WKZOOM_API int __cdecl wkZoom_Active();
//Requested zoom: 1 is WA's normal view, 2 shows half as much twice as large, 0.5 shows twice as much.
WKZOOM_API float __cdecl wkZoom_Get();
//The zoom is clamped to the range of the running match and eased in over a few frames.
WKZOOM_API void __cdecl wkZoom_Set(float Zoom);
//Moves by whole zoom levels: positive zooms in, negative zooms out.
WKZOOM_API void __cdecl wkZoom_Step(int Levels);
//Limits of the running match, both 1 outside a match.
WKZOOM_API void __cdecl wkZoom_Range(float* OutMin, float* OutMax);
//World pixels across and down that the view shows at the requested zoom, 0 outside a match.
WKZOOM_API void __cdecl wkZoom_ViewSize(int* OutW, int* OutH);
//Sizes of the frame being drawn now, which follow the eased zoom frame by frame.
WKZOOM_API void __cdecl wkZoom_GetFrame(FWkZoomFrame* Out);
//The one overlay drawn at order 100 (the HUD), null removes it.
WKZOOM_API void __cdecl wkZoom_SetOverlay(FWkZoomOverlay Overlay, void* User);
//A further overlay that stays for good; lower orders are drawn first, so under the others (0 on failure).
//Order 100 is taken by wkZoom_SetOverlay.
WKZOOM_API int __cdecl wkZoom_AddOverlay(FWkZoomOverlay Overlay, void* User, int Order);
