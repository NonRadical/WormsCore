//Shared between the files of wkAI.dll.
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

//The Lua is WormForge's: wkLua.dll exports its C API and this module works on the interpreter that DLL owns.
//Its errors are raised with longjmp, so this module is built with /EHa to have them unwind C++ objects.
extern "C" {
#include "../lua/lua.h"
#include "../lua/lauxlib.h"
}

//Add to an address linked at 0x400000 to get where it is in this process.
extern DWORD Delta;

void Logf(const char* Format, ...);

template <class T> T* At(DWORD Address) {
    return reinterpret_cast<T*>(Address + Delta);
}

template <class T> T& Field(BYTE* Object, DWORD Offset) {
    return *reinterpret_cast<T*>(Object + Offset);
}

//Reads x and y from the table at Index (a worm or a plain position); false when they are missing.
bool ToPosition(lua_State* L, int Index, int* X, int* Y);

//A worm's stats from its team folder's roster (0 to 100 each); false when the worm has none.
struct FWormStats { int Int, Str, Agi; };
bool StatsOf(BYTE* Worm, FWormStats* Out);
//Forgets the rosters, so the next match reads them again.
void StatsReset();
//Adds `stats` to the table on top of the stack (the `ai` table).
void OpenStats(lua_State* L);
//Registers the global table `nav`.
void OpenNav(lua_State* L);
//Adds `shot` to the table on top of the stack (the `ai` table).
void OpenShot(lua_State* L);
//The match's world object (what an entity's +0x2C points at), null outside a match.
BYTE* GameWorld();
//Counts the frames of the match.
unsigned FrameNumber();

//Seconds left on the turn clock, negative when it cannot be read.
double TurnSecondsLeft();
bool InRetreat();
//The scheme's retreat time in seconds for a weapon used on the ground, or in flight and on a rope, bungee or parachute; -1 unknown.
double RetreatSeconds(bool bFlying);
