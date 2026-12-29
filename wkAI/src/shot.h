//Works out the aim and power that send a weapon from one place to another, by flying each try through the land bits.
#pragma once
#include "../../wkNav/src/nav.h"
#include <vector>

namespace Shot {

//How a weapon flies, measured in the game.
struct FWeapon {
    bool bWind;    //The wind pushes it.
    bool bBounces; //It bounces and goes off when its fuse runs out, instead of going off on contact.
    double Start;  //Pixels from the worm's position, along the aim, to where it starts.
};
const FWeapon Bazooka = {true, false, 14};
const FWeapon Grenade = {false, true, 0};

//The land a shot is flown through: the cells of the navigation map, which have the other worms stamped in.
struct FLand {
    const uint8_t* Cells = nullptr;
    int W = 0, H = 0;
    //Optional W*H bytes, zeroed for each new map, where Touching keeps its answers for the cells (1 clear, 2 touching).
    uint8_t* Memo = nullptr;
    //Crates and mines: a worm walks into them, so the map leaves them out, but a shot meets them.
    const Nav::FSolidBox* Loose = nullptr;
    int LooseCount = 0;
    //Oil drums: stamped into the cells, yet not land to a homing weapon looking for land to avoid.
    const Nav::FSolidBox* NotLand = nullptr;
    int NotLandCount = 0;
    bool Solid(int X, int Y) const {
        if (X >= 0 && Y >= 0 && X < W && Y < H && (Cells[static_cast<size_t>(Y) * W + X] & Nav::ECell::Solid) != 0) return true;
        for (int I = 0; I < LooseCount; ++I)
            if (X >= Loose[I].Left && X <= Loose[I].Right && Y >= Loose[I].Top && Y <= Loose[I].Bottom) return true;
        return false;
    }
    //Whether a bouncing weapon at this pixel touches land: its mask is a box 7 wide and 5 high (read from a grenade in the game).
    bool Touching(int X, int Y) const;
};

struct FWorld {
    double Gravity = 0.24, Wind = 0; //Pixels per frame, per frame.
    int WaterY = 0x7FFFFFF;
    const int* Sine = nullptr; //The game's sine table (0x6A1860: 16.16, 1024 steps a circle, read up to index 1281); null = plain sines, a little off the game's launch.
    double FracX = 0, FracY = 0; //The part of a pixel the shooter stands past its whole position: a thrown weapon starts exactly there.
};

struct FResult {
    double Aim = 0, Power = 0; //Aim: 0 straight down, 0.5 level, 1 straight up; power 0 to 1.
    int Facing = 1;            //-1 left, 1 right.
    int Fuse = 0;              //Seconds, for a weapon with a fuse.
    int Frames = 0;            //Frames until it goes off.
    double X = 0, Y = 0;       //Where it goes off.
    double Miss = 0;           //Pixels from there to the target.
    int Bounces = 0;
    bool bGrazes = false;      //It passes close by land on the way: the real flight may clip it.
    bool bRated = false;       //It was flown again under an aim error, and the three fields below are set.
    double ExpectedMiss = 0;   //The miss to expect with that error: the average over flights with aim and power off to each side.
    double WorstMiss = 0;      //The largest miss among those flights.
    double Closest = 0;        //The nearest to the shooter any of them goes off.
    bool bJudged = false;      //A judge rated it.
    double Value = 0;          //What the judge gave it.
    bool bRough = false;       //It comes from a rough solve: a few flights, no finer pass, no rating.
    bool bHomed = false;       //A homing weapon got as far as steering.
    bool bTimedOut = false;    //A homing weapon stopped steering before it went off.
};

//Rates a try by where it means to go off, higher is better: with one the solver picks by this value and no longer by the miss.
//It is asked about the try as aimed only, never about the flights off its aim, whose outcome it is handed as ExpectedMiss, WorstMiss and Closest.
struct FJudge {
    double (*Rate)(void* User, const FResult& Try) = nullptr;
    void* User = nullptr;
};

//How far off a shot may be when it is fired: aim and power in their own 0 to 1 units, fuse in seconds.
//How hard a solver looks: every pass, a few flights on a coarse grid, or one flight of a guess made without the land or the wind.
enum class ESolve { Full, Fast, Guess };

struct FError {
    double Aim = 0, Power = 0;
    int Fuse = 0;
};

//How a homing weapon flies: fields of its weapon record.
struct FHoming {
    int ArmMs = 500, HomeMs = 3500; //Time before it steers and time it steers for, counted down 20 a frame.
    bool bDodges = false;           //It steers round land: the pigeon and the magic bullet.
    double FixedPower = 0;          //The power it always leaves with; 0 for one the player charges.
};

//What a homing flight takes from the game: the map's width and the game's own length and angle routines, so the numbers are the game's.
struct FHomingWorld {
    int Width = 0;
    int Gravity = 0x3D70;                      //16.16.
    int (__stdcall* Length)(int* Vector) = nullptr; //The vector's length in 16.16; it leaves the vector one unit long.
    int (*Angle)(int X, int Y) = nullptr;      //The angle of (x, y) on a 16-bit circle, 0 along +y.
};

//The model's flight of a homing weapon toward its marker, x, y pairs a frame.
void HomingPath(const FLand& Grid, const FWorld& World, const FHomingWorld& Game, const FHoming& Weapon, Nav::FPoint From, Nav::FPoint Marker, double Aim, double Power, int Facing, std::vector<double>* Out);

//The aim (and power, for a charged weapon) that makes a homing weapon marked at Marker go off nearest Target; false when no try goes off on the map.
bool SolveHoming(const FLand& Grid, const FWorld& World, const FHomingWorld& Game, const FHoming& Weapon, Nav::FPoint From, Nav::FPoint Target, Nav::FPoint Marker, const FJudge* Judge, FResult* Out, ESolve Mode = ESolve::Full);

//A weapon a standing worm lets go: it leaves the worm's place at a small fixed speed, 54 degrees up to the side the worm faces whatever its aim, bounces as a grenade does and lies where it stops.
//Measured with droptest.lua: the same 7 by 5 mask, the entity's fields +0x6C, +0x70 and +0x74 for what a hit keeps.
struct FDropped {
    double Aim, Power;                     //The direction it leaves in (as a shot's aim) and the share of the full launch speed.
    int WallKeeps, FloorKeeps, SlideKeeps; //16.16: speed kept off a wall, off a floor, and along either.
    int Frames;                            //How long it is followed.
};
const FDropped Dynamite = {0.8, 0.05, 0x9999, 0x4CCC, 0, 250};
const FDropped Mine = {0.8, 0.05, 0x9999, 0x9999, 0, 400};

struct FDrop {
    bool bLost = false;    //It went into the water or off the map; X, Y are where.
    bool bResting = false; //It lay still when the flight ended.
    double X = 0, Y = 0;
    int Frames = 0;        //Frames until it lay still, or all it was followed for.
    int Bounces = 0;
};

//Where a dropped weapon ends up; Path, when given, gets x, y pairs a frame.
FDrop Drop(const FLand& Grid, const FWorld& World, const FDropped& Weapon, Nav::FPoint From, int Facing, std::vector<double>* Path = nullptr);

//Where the solver's model has a shot on each frame (x, y pairs), to compare with the real flight.
void Path(const FLand& Grid, const FWorld& World, const FWeapon& Weapon, Nav::FPoint From, double Aim, double Power, int Facing, std::vector<double>* Out);

//The try that goes off nearest the target; false when no try goes off on the map.
//With an error the best tries are flown again with aim and power off to each side, and the one with the lowest expected miss wins.
//With a judge those tries are rated by it, and the one with the highest value wins.
bool Solve(const FLand& Grid, const FWorld& World, const FWeapon& Weapon, Nav::FPoint From, Nav::FPoint Target, const FError* Error, const FJudge* Judge, FResult* Out, ESolve Mode = ESolve::Full);

}
