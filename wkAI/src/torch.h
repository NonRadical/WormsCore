//Blow torch model: how far a dig gets, by the game's own rule (frame routine 0x51A8F0) run on a copy of the land.
#pragma once
#include "../../wkNav/src/nav.h"
#include <vector>

namespace Torch {

//One of the game's dig shapes: the land pixels it removes, as offsets from the point it is put at.
struct FBrush {
    std::vector<Nav::FPoint> Erase;
};

//Up, level and down facing left, then the same facing right.
struct FBrushes {
    FBrush Of[6];
    bool bRead = false;
};

enum class EStop {
    Time,    //The torch burned out.
    Length,  //The run asked for was dug.
    Blocked, //The worm did not fit where the torch moved it.
    NoFloor, //No floor was left within reach under the worm.
};

struct FDig {
    int Frames = 0;
    int X = 0, Y = 0; //Where the worm is when the torch goes out, in 16.16.
    int Fall = 0;     //Pixels the worm then drops to its rest, -1 when nothing is under it.
    int WallFrames = 0; //Frames in which the worm moved to where land stood before the cut: the part of the dig that is through land.
    int Cut = 0;      //Land pixels removed.
    EStop Stop = EStop::Time;
    std::vector<Nav::FPoint> Trail; //The worm's place every few pixels, the last one where it stops.
};

//Reads the six shapes from the game's land object (the world's +0x20); false when they are not what is expected.
bool ReadBrushes(const unsigned char* World, FBrushes& Out);
//The y part of the torch's direction in 16.16 (up is negative) for an aim (0 down, 0.5 level, 1 up), from the game's sine table.
//The torch is a third again as steep as the aim, so the worm moves 0.54 px across and 0.432 times this down each frame.
int DirectionY(const int* Sine, double Aim);
//Digs from a worm position in 16.16 (the game starts from the whole pixel) until the torch goes out or `MaxRun` pixels across are dug.
void Dig(const Nav::FMap& Map, const FBrushes& Brushes, int X, int Y, int Facing, int DirY, int MaxRun, int Frames, FDig& Out);

}
