//The air above a Nav::FMap as a mesh: where a flying worm fits, cut into rectangles, and the jet pack queries on it.
//The mesh is kept in tiles so that a change to the land only recuts the tiles it touches.
#pragma once
#include <cstdint>
#include <vector>

#include "nav.h"

namespace Nav {

//The jet pack as WA 3.8.1 flies it (see navigation/jetpack.md), and how carefully to plan with it.
struct FJetpack {
    int Fuel = 30 << 16;    //16.16 fuel units as the scheme gives them; 0 is unlimited.
    int Burn = 0x30A4;      //16.16 fuel a frame of powered flight uses: 0.19 measured in test flights, both thrusters mostly on.
    int MaxSpeed = 0x50000; //16.16 pixels per frame: WA caps each axis at this while the pack is on.
    int Cruise = 0x28000;   //16.16 pixels per frame the estimate counts on: half the cap, for speeding up and braking.
    int Reserve = 6 << 16;  //16.16 fuel kept back for take-off and landing: test flights used about 1 and 3.5 to 5.6.
    int LandInset = 6;      //A landing keeps this many columns from the ends of its platform, where the platform is long enough.
};

//A rectangle of worm positions that are all clear: any straight flight inside it is free of land.
struct FAirRect {
    int16_t X0, Y0, X1, Y1;   //Inclusive; Y runs from -Sky.
    int Portals, PortalCount; //Ways out, in FAirMesh::Portals.
    int Entries, EntryCount;  //Ways in, in FAirMesh::Entries.
};

//The shared border of two touching rectangles, seen from `From`.
struct FAirPortal {
    int From, To;
    int16_t X0, Y0, X1, Y1; //The positions of `To` along the border (a row or a column of cells).
    int8_t Dx, Dy;          //The step from `From` into them.
};

struct FAirMesh {
    static const int TileSize = 64;
    int W = 0, H = 0;
    int Sky = 0;    //Rows above the top of the land that count as flyable.
    int Margin = 0; //Pixels of air kept around the worm.
    int Cols = 0, Rows = 0;
    std::vector<FAirRect> Rects;
    std::vector<FAirPortal> Portals; //Grouped by `From`.
    std::vector<int> Entries;        //Portal indices grouped by `To`.

    void Build(const FMap& Map, int Margin = 2, int Sky = 64);
    //The land changed inside this box (and `Map` is rebuilt): recut the tiles it can affect.
    //Returns how many.
    int Update(const FMap& Map, int X0, int Y0, int X1, int Y1);
    //The rectangle holding a position, -1 when a worm does not fit there with the margin.
    int RectAt(int X, int Y) const;

private:
    struct FTile {
        std::vector<FAirRect> Rects;
        std::vector<FAirPortal> Portals; //`From` is the rectangle's number in the tile, `To` is tile * 65536 + number.
        std::vector<uint16_t> Ids;       //Rectangle number per cell, 0xFFFF none.
        int First = 0;
    };
    std::vector<FTile> Tiles;
    void Cut(const FMap& Map, int Tile);
    void Join(int Tile);
    void Compile();
    int LocalAt(int X, int Y) const;
};

//Pixels of thrust a straight flight between two positions takes: the distance across or the climb, whichever is more.
//Sinking straight down is free.
//Straight legs are the cheapest under this measure, which is what lets a string pulled tight through the mesh be the answer.
int Thrust(FPoint From, FPoint To);

//Where a worm can fly from one spot.
//Costs are in pixels of thrust.
struct FFlight {
    int FuelPerPixel = 0; //16.16.
    int Reserve = 0;
    int Limit = -1;          //Highest cost the fuel pays for, -1 without a limit.
    FPoint Start = {0, 0};   //Where the worm stands.
    FPoint Takeoff = {0, 0}; //The first clear position straight above.
    int StartRect = -1, StartCost = 0;
    std::vector<int> PortalCost;     //Per portal: cost to have passed it, -1 not reached.
    std::vector<FPoint> PortalPoint; //Where it was passed.
    std::vector<int> PortalFrom;     //The portal before it, -1 from the take-off.
    std::vector<int> PlatformCost;   //Per platform: cheapest flight to a landing on it, -1 none.
    std::vector<FPoint> Landing;     //The standing position landed on.
    std::vector<FPoint> Approach;    //The clear position above it where the flight ends.
    std::vector<int> PlatformVia;    //Last portal of that flight, -1 none.
    std::vector<int> PlatformFrames; //How long that flight takes.
    //Fuel (16.16) a flight of this cost is expected to use.
    int Fuel(int Cost) const { return Reserve + static_cast<int>(static_cast<long long>(Cost) * FuelPerPixel); }
};
//`LimitFrames`: flights longer than this are left out, -1 for no limit.
FFlight Fly(const FMap& Map, const FAirMesh& Air, int X, int Y, const FJetpack& Jet, int LimitFrames = -1);
//The flight to a platform as straight legs: stand, take-off, corners, approach, landing.
//Empty when it is not reached.
//The points are in half pixels (twice the position), since a corner can sit on the border between two cells.
std::vector<FPoint> FlyPath(const FAirMesh& Air, const FFlight& Flight, int Platform);

//One planned flight to a chosen standing position.
struct FFlightPlan {
    std::vector<FPoint> Path; //As FlyPath gives it, in half pixels.
    int Cost = 0;             //Pixels of thrust.
    int Fuel = 0;             //16.16, as FFlight::Fuel counts it.
    int Frames = 0;
};
//Plan the flight of `Flight` (from its start) to the standing position `Stand`; false when the search did not get there.
bool FlyTo(const FMap& Map, const FAirMesh& Air, const FFlight& Flight, const FJetpack& Jet, FPoint Stand, FFlightPlan* Plan);

//Plan the flight of `Flight` to an air position, where the worm does not land; false when the position is not clear or not reached.
bool FlyToAir(const FAirMesh& Air, const FFlight& Flight, const FJetpack& Jet, FPoint Point, FFlightPlan* Plan);

//One area a worm can get to.
struct FAreaAccess {
    int Area;
    uint8_t Need;   //Ground: hardest move needed (ELinkKind).
    bool bDirect;   //Flight: the worm lands in the area itself; false when it lands elsewhere and goes on by ground.
    bool bByGround; //Flight: the area is also reachable without the jet pack.
    int Fuel;       //Flight: 16.16 fuel expected, 0 for ground.
    int Frames;     //Earliest the worm can stand in the area.
    int Platform;   //Flight: the platform landed on.
    FPoint Land;    //Flight: where the worm comes down.
};

//The answer to "where can this worm go": areas by ground moves, and areas with the jet pack (cheapest first).
struct FAccess {
    int Platform = -1, Area = -1; //Where the worm stands, -1 when it is not standing anywhere.
    FReach Reach;                 //By ground.
    FFlight Flight;
    FReach AirReach; //By ground from every landing of the jet pack, starting at the time the flight took.
    std::vector<FAreaAccess> Ground;
    std::vector<FAreaAccess> Air;
};
//`Seconds`: how long the worm may travel, flight and ground together; negative takes the turn time, 0 is no limit.
//`bCanTakeLethalDrops`: ground moves may use the drops that hurt (see ELinkKind::LethalFall), before or after a flight.
FAccess Access(const FMap& Map, const FAirMesh& Air, int X, int Y, const FJetpack& Jet, double Seconds = -1, bool bCanTakeLethalDrops = false);
//Where the worm can end up when it flies to the air position `Via` and has `AfterFrames` from there, with no fuel counted after it.
//That is a weapon let go of in flight: the retreat time is what is left, and the jet pack burns nothing during it.
//`Flight` is then the search from `Via` and the times in `AirReach` and `Air` count from the worm's start; `Reach` and `Ground` are left empty.
//0 when the worm can fly to `Via`, and `ToVia` gets that flight; 1 when a worm does not fit at `Via`, 2 when the fuel or `Seconds` do not get it there.
int AccessVia(const FMap& Map, const FAirMesh& Air, int X, int Y, const FJetpack& Jet, FPoint Via, double Seconds, int AfterFrames, bool bCanTakeLethalDrops, FAccess* Out,
               FFlightPlan* ToVia);

}
