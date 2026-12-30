//Blow torch model: see torch.h.
#include "torch.h"
#include <cmath>
#include <cstdint>
#include <cstring>

namespace Torch {

namespace {
const int PhaseStep = 0xF5C;    //The stride's phase gained a frame (0.06).
const int Stride = 9;           //Pixels across one whole phase moves the worm.
const int Climb = 0x6E97;       //Pixels up or down a frame at a vertical direction: 9 * 0.06 * 4/5.
const int Slant = 0x1999;       //A direction this far off level takes the up or down shape.
const int MostFrames = 340;     //A longer burn would leave the part of the land a dig is run on.
const int FloorWithin = 6;      //With no floor this near under the worm the torch goes out.
const int HalfW = 190, HalfH = 110; //The part of the land round the start that a dig can change.
const int TrailEvery = 3;       //Pixels across between the points kept.
const int FallMost = 600;       //Pixels down the worm's rest is looked for.
const int BrushSize = 42;
const int WallLift = 4;       //Land this far above the worm's feet is wall, not floor.

int Mul16(int A, int B) {
    return static_cast<int>((static_cast<long long>(A) * B) >> 16);
}

//The land with what the torch has removed so far.
struct FLand {
    const Nav::FMap& Map;
    int Left, Top;
    std::vector<uint8_t> Gone;

    FLand(const Nav::FMap& M, int Cx, int Cy) : Map(M), Left(Cx - HalfW), Top(Cy - HalfH), Gone((2 * HalfW + 1) * (2 * HalfH + 1), 0) {}

    //True when a land pixel went.
    bool Erase(int X, int Y) {
        const int Dx = X - Left, Dy = Y - Top;
        if (Dx < 0 || Dy < 0 || Dx > 2 * HalfW || Dy > 2 * HalfH) return false;
        uint8_t& Cell = Gone[Dy * (2 * HalfW + 1) + Dx];
        if (Cell || !(Map.Cell(X, Y) & Nav::ECell::Solid)) return false;
        Cell = 1;
        return true;
    }
    bool Solid(int X, int Y) const {
        if (!(Map.Cell(X, Y) & Nav::ECell::Solid)) return false;
        const int Dx = X - Left, Dy = Y - Top;
        return Dx < 0 || Dy < 0 || Dx > 2 * HalfW || Dy > 2 * HalfH || !Gone[Dy * (2 * HalfW + 1) + Dx];
    }
    //True when the worm's mask at a position touches land.
    bool Blocked(int X, int Y) const {
        for (const Nav::FBodyRow& Row : Map.Body.Rows)
            for (int Dx = Row.Left; Dx <= Row.Right; ++Dx)
                if (Solid(X + Dx, Y + Row.Dy)) return true;
        return false;
    }
    //The same test on the land as it was before the dig.
    bool WasBlocked(int X, int Y) const {
        for (const Nav::FBodyRow& Row : Map.Body.Rows)
            for (int Dx = Row.Left; Dx <= Row.Right; ++Dx)
                if (Map.Cell(X + Dx, Y + Row.Dy) & Nav::ECell::Solid) return true;
        return false;
    }
};

template <class T> T Read(const unsigned char* Object, int Offset) {
    T Value;
    memcpy(&Value, Object + Offset, sizeof(T));
    return Value;
}
}

bool ReadBrushes(const unsigned char* World, FBrushes& Out) {
    Out.bRead = false;
    if (!World) return false;
    const unsigned char* Land = Read<const unsigned char*>(World, 0x20);
    if (!Land) return false;
    for (int I = 0; I < 6; ++I) {
        //A shape: the image of what it removes, an edge image, width, height and the point it is put by.
        const unsigned char* Brush = Read<const unsigned char*>(Land, 0x88 + (6 + I) * 4);
        if (!Brush) return false;
        const unsigned char* Image = Read<const unsigned char*>(Brush, 0);
        const int W = Read<int>(Brush, 8), H = Read<int>(Brush, 0xC), HotX = Read<int>(Brush, 0x10), HotY = Read<int>(Brush, 0x14);
        if (!Image || W != BrushSize || H != BrushSize) return false;
        //The image is one bit a pixel.
        const unsigned char* Bits = Read<const unsigned char*>(Image, 8);
        const int RowBytes = Read<int>(Image, 0x10);
        if (!Bits || RowBytes < (W + 7) / 8 || RowBytes > 64 || Read<int>(Image, 0x14) < W || Read<int>(Image, 0x18) < H) return false;
        Out.Of[I].Erase.clear();
        for (int Y = 0; Y < H; ++Y)
            for (int X = 0; X < W; ++X)
                if ((Bits[Y * RowBytes + (X >> 3)] >> (X & 7)) & 1) Out.Of[I].Erase.push_back({X - HotX, Y - HotY});
        if (Out.Of[I].Erase.empty()) return false;
    }
    Out.bRead = true;
    return true;
}

int DirectionY(const int* Sine, double Aim) {
    //The torch's own case in the direction routine (0x51CDF0): a third again as steep as the aim, in steps of 256 on a 16-bit circle.
    const int AimField = static_cast<int>(Aim * 0x10000);
    const int Angle = ((2 * AimField - 0x10000) / 3 + 0x4000) & ~0xFF;
    if (!Sine) return static_cast<int>(std::cos(Angle * 3.14159265358979 / 0x8000) * 65536);
    return Sine[((Angle >> 6) & 0x3FF) + 0x100];
}

void Dig(const Nav::FMap& Map, const FBrushes& Brushes, int X, int Y, int Facing, int DirY, int MaxRun, int Frames, FDig& Out) {
    Frames = Frames < MostFrames ? Frames : MostFrames;
    Out = FDig();
    Out.X = X;
    Out.Y = Y;
    const int StartX = X >> 16;
    FLand Land(Map, StartX, Y >> 16);
    const FBrush& Brush = Brushes.Of[(Facing < 0 ? 0 : 3) + (DirY < -Slant ? 0 : DirY > Slant ? 2 : 1)];
    int Phase = 0, StrideX = X, LastTrail = StartX;
    Out.Trail.push_back({StartX, Y >> 16});
    while (Out.Frames < Frames) {
        //The stride: each whole phase starts again from where the worm is.
        const int Next = Phase + PhaseStep;
        if ((Next >> 16) != (Phase >> 16)) StrideX = X;
        Phase = Next;
        const int Nx = StrideX + Facing * Stride * (Phase & 0xFFFF);
        int Ny = Y + Mul16(DirY, Climb);
        const int Px = Nx >> 16, Py = Ny >> 16;
        //The shape clears land well ahead of the worm, so wall is counted on the land from before the dig.
        if (Land.WasBlocked(Px, Py - WallLift)) ++Out.WallFrames;
        for (const Nav::FPoint& P : Brush.Erase) Out.Cut += Land.Erase(Px + P.X, Py + P.Y) ? 1 : 0;
        if (Land.Blocked(Px, Py)) {
            Out.Stop = EStop::Blocked;
            break;
        }
        if (!Land.Blocked(Px, Py + FloorWithin)) {
            Out.Stop = EStop::NoFloor;
            break;
        }
        //The worm settles toward a floor a few pixels under it.
        if (!Land.Blocked(Px, Py + 5)) Ny += 3 << 16;
        else if (!Land.Blocked(Px, Py + 4)) Ny += 2 << 16;
        else if (!Land.Blocked(Px, Py + 3)) Ny += 1 << 16;
        X = Nx;
        Y = Ny;
        ++Out.Frames;
        if ((X >> 16) - LastTrail >= TrailEvery || LastTrail - (X >> 16) >= TrailEvery) {
            LastTrail = X >> 16;
            Out.Trail.push_back({X >> 16, Y >> 16});
        }
        if (((X >> 16) - StartX) * Facing >= MaxRun) {
            Out.Stop = EStop::Length;
            break;
        }
    }
    Out.X = X;
    Out.Y = Y;
    Out.Trail.push_back({X >> 16, Y >> 16});
    //Where the worm comes to rest once the torch is out.
    const int Px = X >> 16, Py = Y >> 16;
    Out.Fall = -1;
    for (int Down = 0; Down <= FallMost && Py + Down < Map.H; ++Down) {
        if (Land.Blocked(Px, Py + Down + 1)) {
            Out.Fall = Down;
            break;
        }
    }
}

}
