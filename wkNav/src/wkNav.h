//Interface of wkNav.dll for other native modules.
//Find the functions with GetProcAddress.
#pragma once

#ifdef WKNAV_BUILD
#define WKNAV_API extern "C" __declspec(dllexport)
#else
#define WKNAV_API extern "C" __declspec(dllimport)
#endif

//Debug overlay: 0 off, 1 level data and the active worm's reach, 2 also every jump link, 3 also the air's outline and the jet pack reach, 4 also the air mesh's portals, 5 only what enemies see of the active worm's reach.
WKNAV_API void __cdecl wkNav_SetDebug(int Mode);
WKNAV_API int __cdecl wkNav_GetDebug();

//Asks for the data to be kept built even with the overlay off.
//Returns 1 once the data matches the land as it is now.
//Call on the game's thread, in a match.
WKNAV_API int __cdecl wkNav_Request(void);

struct FWkNavFlight {
    //The standing position the flight ends on.
    int LandX, LandY;
    //Fuel the flight is expected to use, 16.16.
    int Fuel;
    //How long the flight is expected to take.
    int Frames;
    //Fuel the scheme gives a jet pack, 16.16, 0 for unlimited.
    int HaveFuel;
    //1 when the landing can also be reached without the jet pack.
    int bByGround;
};

//Plans a jet pack flight for a worm standing at (X, Y) to the standing position nearest (ToX, ToY).
//With ToX < 0 the module picks a far landing itself.
//Points takes the flight's corners as x, y pairs in half pixels (stand, take-off, corners, approach, landing).
//Returns the number of points, 0 when there is no flight, -1 when the data is not ready.
//Call on the game's thread, in a match.
WKNAV_API int __cdecl wkNav_PlanFlight(int X, int Y, int ToX, int ToY, int* Points, int Capacity, FWkNavFlight* Out);

//Something stamped into the data's land: another worm, or an object a worm collides with.
const int WkNavKindWorm = 0x12, WkNavKindOilDrum = 30;
struct FWkNavObstacle {
    //WA's kind of entity: WkNavKindWorm, WkNavKindOilDrum, or another number.
    int Kind;
    int X, Y;
    //Team * 16 + index for a worm, 0 for anything else.
    int WormId;
    //The box its collision mask covers, in world pixels.
    int Left, Top, Right, Bottom;
};

//The navigation data itself, for a module that compiles nav.h, air.h and sight.h into its own code.
//Map points at a const Nav::FMap and Air at a const Nav::FAirMesh; both stay valid and unchanged until the handle is released.
//MapSize and AirSize are the sizes of those types as wkNav was built, to compare with your own before reading.
struct FWkNavData {
    void* Handle;
    const void* Map;
    const void* Air;
    int MapSize, AirSize;
    //The scheme's jet pack fuel (16.16, 0 unlimited) and its speed cap (16.16 pixels a frame).
    int JetFuel, JetSpeed;
    //1 when the data matches the land as it is now.
    int bFresh;
    //What was stamped into the land, valid as long as the handle.
    const FWkNavObstacle* Obstacles;
    int ObstacleCount;
};
//Asks for the data to be kept built, like wkNav_Request, and hands out what there is.
//Returns 0 when nothing is built yet; otherwise release the handle when done with it.
//Call on the game's thread, in a match.
WKNAV_API int __cdecl wkNav_Acquire(FWkNavData* Out);
WKNAV_API void __cdecl wkNav_Release(void* Handle);
