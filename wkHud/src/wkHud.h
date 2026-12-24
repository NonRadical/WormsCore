//Interface of wkHud.dll for other native modules.
//Find the functions with GetProcAddress.
#pragma once

#ifdef WKHUD_BUILD
#define WKHUD_API extern "C" __declspec(dllexport)
#else
#define WKHUD_API extern "C" __declspec(dllimport)
#endif

//What a site calls, which fixes the meaning of its registers and stack arguments.
//Positions are 16.16 fixed point.
enum class EWkHudKind : int {
    //Bakes text into a bitmap: args = textbox, text, font, fill, border, out width, out height, scale.
    Text,
    //Bitmap at a screen position: edx = y; args = layer, x, bitmap, 0, width, height, flags.
    ScreenBitmap,
    //Sprite at a screen position: eax = y; args = layer, x, sprite, frame.
    ScreenSprite,
    //Bitmap at a world position: edx = y; args = layer, x, bitmap, width, height, flags.
    Bitmap,
    //Sprite at a world position: eax = y; args = layer, x, sprite, frame.
    Sprite,
    //As Bitmap through an entity: args = entity, layer, x, y, bitmap, width; ecx = height, eax = flags.
    EntityBitmap,
    //As Sprite through an entity: args = entity, layer, x; other values in registers.
    EntitySprite,
    //Another queued draw (line, fill, tiled or clipped sprite).
    Draw,
    //A whole WA function that draws one piece; skipping it skips everything inside.
    Call,
};

//Registers at the call, in the order pushad leaves them; all may be changed.
struct FWkHudRegs { unsigned long Edi, Esi, Ebp, Esp, Ebx, Edx, Ecx, Eax; };

struct FWkHudCall {
    int Site;
    EWkHudKind Kind;
    const char* Name;
    //The EWkHudKind::Call site whose function is running this call, or -1.
    int Parent;
    FWkHudRegs* Regs;
    //The call's stack arguments, first one at [0]; may be changed.
    unsigned long* Args;
    void* User;
};

//Return nonzero to drop WA's own draw for this call (ignored for EWkHudKind::Text sites).
typedef int (__cdecl* FWkHudCallback)(FWkHudCall* Call);

struct FWkHudSiteInfo { unsigned long Address, Hits, bHidden; };

WKHUD_API int __cdecl wkHud_Count();
WKHUD_API const char* __cdecl wkHud_Name(int Site);
WKHUD_API int __cdecl wkHud_Kind(int Site);
//First site at or after From with this name; an element drawn in several steps has several sites.
WKHUD_API int __cdecl wkHud_Find(const char* Name, int From);
WKHUD_API void __cdecl wkHud_SetHidden(int Site, int bHidden);
WKHUD_API void __cdecl wkHud_SetCallback(int Site, FWkHudCallback Callback, void* User);
