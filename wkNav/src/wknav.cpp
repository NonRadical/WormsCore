//wkNav: navigation data for Worms Armageddon 3.8.1 levels (nav.h), kept current with the land, plus a debug overlay.
//Nothing here changes the game: the module reads the land's collision bits, builds the data on a worker thread and, in debug mode, draws it over the match from the Direct3D 9 present calls.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d9.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "air.h"
#include "sight.h"
#include "nav.h"
#include "paint.h"
#include "wkNav.h"
#include "../../common/settings.h"

namespace {
//Addresses in WA.exe 3.8.1 as linked at 0x400000; the image is relocated at run time.
const DWORD ImageBase = 0x400000;
const DWORD SessionAddress = 0x7A0884; //GameSession*, null outside a match.
const DWORD SineTable = 0x6A1860;      //16.16 sines, 1024 steps to the turn.
const DWORD ShapeVtable = 0x66B268;    //Collision shape; slot 4 tests it against another shape.
const DWORD SessionRuntime = 0xA0, RuntimeWorld = 0x488;
const DWORD WorldDisplay = 0x4, WorldLandscape = 0x20, WorldGameInfo = 0x24, WorldWeapons = 0x510, WorldShapes = 0x464, WorldCollision = 0x528, WorldWater = 0x5E0;
const DWORD WorldCameraX = 0x8CEC, WorldCameraY = 0x8CF0;
const DWORD DisplayW = 0x3548, DisplayH = 0x354C;
const DWORD LandscapeGrid = 0x914;
const DWORD GridBits = 0x8, GridBpp = 0xC, GridStride = 0x10, GridW = 0x14, GridH = 0x18;
const DWORD CollisionGravity = 0x22C, CollisionWind = 0x230, CollisionLayers = 0x28, LayerSize = 0x10, LayerCount = 0x8, LayerItems = 0xC;
const DWORD EntityMask = 0x34; //Bit per collision layer the entity is stopped by.
const DWORD EntityKind = 0x20, EntityX = 0x84, EntityY = 0x88, EntityShape = 0xDC, WormTurn = 0x104, WormTeam = 0xFC, WormIndex = 0x100;
const DWORD ShapeMasked = 0x4, ShapeW = 0xC, ShapeH = 0x10, ShapeCx = 0x14, ShapeCy = 0x18, ShapeGrids = 0x1C;
const int LayerLand = 1, LayerWorms = 2, KindWorm = 0x12, WormShapeIndex = 3;
const int MaxPassed = 64;
const int Layers = 32, MaxObstacles = 256, MaxHazards = 320, MaxEyes = 64;
//What the navigation does with each kind of entity.
//Crates are walked into and collected, so they are left out.
//A mine goes off when a worm's position is within its range (|dx| + |dy|, routine 0x507140, range at mine+0x120).
//A flame (kind 0x18, not in the collision layers) burns what is within a box around it (0x54FAD0): 5 px plus 15 times its size at +0x34.
const int KindMine = 8, KindCrate = 15, KindFire = 0x18;
const DWORD MineRange = 0x120, FireX = 0x40, FireY = 0x44, FireSize = 0x34, FireAlive = 0x6C;
const DWORD RuntimeRoot = 0x8, EntityChildCount = 0x10, EntityChildren = 0x14; //The entity tree, where the flames are found.
const int HazardMargin = 2; //Pixels added around a flame's zone.
const int MineZonePercent = 100; //A mine's zone as a share of its trigger range: under 100 a worm passing the outer part sets the mine off.
const int FireGrid = 8; //Flames flicker: their zones are rounded out to this many pixels so the data is not rebuilt every frame.
const int MaxTree = 8192;
const DWORD WormStoppedBy = 0x420CC6; //A worm's mask when none can be read: land, worms, mines, oil drums and three more layers.
const int JumpAngle[3] = {0x2AAA, 0x38E3, 0x3D70}; //60 and 80 degrees, and the backflip's 86.4 (take-off code at 0x515F06).

//True when two worm masks this far apart share a pixel.
//A worm standing in the one with the turn is not stamped, since it would leave no place to stand; one that only stands close blocks the walk and must be.
bool MasksOverlap(int Dx, int Dy) {
    static const Nav::FBody Body = Nav::DefaultBody();
    for (const Nav::FBodyRow& Mine : Body.Rows)
        for (const Nav::FBodyRow& Other : Body.Rows)
            if (Mine.Dy == Other.Dy + Dy && Mine.Left <= Other.Right + Dx && Mine.Right >= Other.Left + Dx) return true;
    return false;
}
const int JumpSpeed = 0x48000;
const DWORD WeaponJetFuel = 0x7098; //The jet pack's entry (62 of 0x1D0 bytes) at +0x38: fuel at the start, 0 unlimited.
const DWORD InfoTurnTime = 0xD932;  //The scheme's turn time in seconds, one byte.
const DWORD InfoJetSpeed = 0xD980;  //16.16 cap on each axis of a jet pack's speed, 0 none.

//Setting, under "nav" in User\settings.json.
const char* const OptionDebug = "debug"; //Overlay mode at start: 0 off, 1 on, 2 with every jump link, 3 with the air's outline and jet pack reach, 4 with the air mesh's portals, 5 only what enemies see of the active worm's reach.
const int TileSize = 2048;

//Colours of the shapes drawn over the level picture (ARGB); the picture's own are in paint.h.
const DWORD ColorAllJumps = 0x90FFA040, ColorDrop = 0xE0D0D0D0, ColorLethalDrop = 0xE0FF4030, ColorChuteDrop = 0xE040D0FF, ColorVertex = 0xFFFFFFFF;
const DWORD ColorReach[3] = {0xFF60FF40, 0xFFFFF030, 0xFFFF7018}; //Walking only, needs a drop, needs a jump.
const DWORD ColorSeen = 0xFF30E040, ColorHidden = 0xFFFF3030, ColorEye = 0xFFFFFFFF; //Mode 5: ground an enemy sees, ground none sees, the enemies.
const DWORD ColorWorm = 0xFFFFFFFF;
const DWORD ColorAirFloor = 0xFFE050FF, ColorAirPath = 0xE0E050FF; //Ground only the jet pack reaches, flights.
//Sizes in window pixels, spacings and the mesh's lift in world pixels.
const float MeshWidth = 3.0f, VertexHalf = 1.75f, LinkWidth = 2.0f, ArrowSize = 7.0f;
const float DropSpacing = 16.0f, JumpSpacing = 20.0f, MeshLift = 4.0f;
const float FlightSpacing = 28.0f;
const int MaxMode = 5, ModeSight = 5;
const int SightStep = 4; //Columns between the positions tested for being in view.
const int AirMargin = 4; //Pixels of air the flight paths keep around the worm.

HMODULE SelfModule = nullptr;
char LogPath[MAX_PATH] = "";
DWORD Delta = 0;
std::atomic<int> DebugMode{0};
bool bWanted = false;    //Another module asked for the data: build it even with the overlay off.
bool bDataFresh = false; //The current data matches the land.

void Logf(const char* Format, ...) {
    FILE* F = nullptr;
    if (fopen_s(&F, LogPath, "a") != 0 || !F) return;
    va_list Args;
    va_start(Args, Format);
    vfprintf(F, Format, Args);
    va_end(Args);
    fputc('\n', F);
    fclose(F);
}

template <class T> T* At(DWORD Address) {
    return reinterpret_cast<T*>(Address + Delta);
}

template <class T> T& Field(BYTE* Object, DWORD Offset) {
    return *reinterpret_cast<T*>(Object + Offset);
}

DWORD ReadOption(const char* Name, DWORD Fallback) {
    return static_cast<DWORD>(WkSetting("nav", Name, static_cast<int>(Fallback)));
}

int Mul16(int A, int B) {
    return static_cast<int>((static_cast<long long>(A) * B) >> 16);
}

//Reading the game.

//Something other than land that stops a worm: another worm, a mine, an oil drum.
struct FObstacle {
    BYTE* Shape;
    int X, Y;
    int Kind, WormId;
    bool operator==(const FObstacle& O) const { return Shape == O.Shape && X == O.X && Y == O.Y; }
};

//What one frame needs from the running match.
struct FView {
    BYTE* World;
    BYTE* Bits;
    int Stride, W, H, Bpp;
    int Water, Gravity, Wind;
    long CameraX, CameraY; //16.16 world position shown at the middle of the frame.
    int LogicalW, LogicalH;
    BYTE* LandShape;
    BYTE* WormShape;
    bool bWorm;            //A worm has the turn.
    long WormX, WormY;     //16.16.
    int JetFuel, JetSpeed; //The scheme's jet pack fuel (-1 unknown) and speed cap (16.16).
    int TurnSeconds;       //The scheme's turn time, 0 untimed, -1 unknown.
    int ObstacleCount;     //Everything a worm collides with, except the land and the worm whose turn it is.
    FObstacle Obstacles[MaxObstacles];
    int PassedCount;       //What is in a worm's layers and not stamped: crates, and anything whose shape is not a mask.
    FObstacle Passed[MaxPassed];
    int HazardCount; //Zones to keep out of: around mines and flames.
    Nav::FHazard Hazards[MaxHazards];
    int EyeCount; //Worms of other teams than the one with the turn.
    Nav::FPoint Eyes[MaxEyes];
};

bool ReadView(FView* Out) {
    __try {
        FView V = {};
        BYTE* Session = *At<BYTE*>(SessionAddress);
        BYTE* Runtime = Session ? Field<BYTE*>(Session, SessionRuntime) : nullptr;
        V.World = Runtime ? Field<BYTE*>(Runtime, RuntimeWorld) : nullptr;
        if (!V.World) return false;
        BYTE* Display = Field<BYTE*>(V.World, WorldDisplay);
        BYTE* Land = Field<BYTE*>(V.World, WorldLandscape);
        BYTE* Collision = Field<BYTE*>(V.World, WorldCollision);
        BYTE* Grid = Land ? Field<BYTE*>(Land, LandscapeGrid) : nullptr;
        if (!Display || !Collision || !Grid) return false;
        V.Bits = Field<BYTE*>(Grid, GridBits);
        V.Bpp = Field<int>(Grid, GridBpp);
        V.Stride = Field<int>(Grid, GridStride);
        V.W = Field<int>(Grid, GridW);
        V.H = Field<int>(Grid, GridH);
        if (!V.Bits || V.W < 16 || V.H < 16 || V.W > 0x7FF0 || V.H > 0x7FF0 || (V.Bpp != 1 && V.Bpp != 8)) return false;
        if (V.Stride < (V.Bpp == 1 ? (V.W + 7) / 8 : V.W)) return false;
        V.Water = Field<int>(V.World, WorldWater);
        V.Gravity = Field<int>(Collision, CollisionGravity);
        V.Wind = Field<int>(Collision, CollisionWind);
        V.CameraX = Field<long>(V.World, WorldCameraX);
        V.CameraY = Field<long>(V.World, WorldCameraY);
        BYTE* Weapons = Field<BYTE*>(V.World, WorldWeapons);
        BYTE* Info = Field<BYTE*>(V.World, WorldGameInfo);
        V.JetFuel = Weapons ? Weapons[WeaponJetFuel] : -1;
        V.JetSpeed = Info ? Field<int>(Info, InfoJetSpeed) : 0;
        V.TurnSeconds = Info ? (Info[InfoTurnTime] <= 127 ? Info[InfoTurnTime] : 0) : -1;
        V.LogicalW = Field<int>(Display, DisplayW);
        V.LogicalH = Field<int>(Display, DisplayH);
        if (V.LogicalW < 2 || V.LogicalH < 2) return false;
        BYTE* Shape = Field<BYTE*>(V.World, WorldShapes + WormShapeIndex * 4);
        if (Shape && Field<DWORD>(Shape, 0) == ShapeVtable + Delta) V.WormShape = Shape;
        BYTE* LandLayer = Collision + CollisionLayers + LayerLand * LayerSize;
        if (Field<int>(LandLayer, LayerCount) > 0) {
            BYTE* Object = Field<BYTE**>(LandLayer, LayerItems)[0];
            BYTE* LandShape = Object ? Field<BYTE*>(Object, EntityShape) : nullptr;
            if (LandShape && Field<DWORD>(LandShape, 0) == ShapeVtable + Delta) V.LandShape = LandShape;
        }
        BYTE* Worms = Collision + CollisionLayers + LayerWorms * LayerSize;
        int Count = Field<int>(Worms, LayerCount);
        BYTE** Items = Field<BYTE**>(Worms, LayerItems);
        for (int I = 0; I < Count && I < 256 && !V.bWorm; ++I) {
            BYTE* Object = Items[I];
            if (!Object || Field<int>(Object, EntityKind) != KindWorm || !Field<int>(Object, WormTurn)) continue;
            V.bWorm = true;
            V.WormX = Field<long>(Object, EntityX);
            V.WormY = Field<long>(Object, EntityY);
            const int Team = Field<int>(Object, WormTeam);
            for (int Other = 0; Other < Count && Other < 256 && V.EyeCount < MaxEyes; ++Other) {
                BYTE* Enemy = Items[Other];
                if (!Enemy || Field<int>(Enemy, EntityKind) != KindWorm || Field<int>(Enemy, WormTeam) == Team) continue;
                V.Eyes[V.EyeCount++] = {static_cast<int>(Field<long>(Enemy, EntityX) >> 16), static_cast<int>(Field<long>(Enemy, EntityY) >> 16)};
            }
        }
        //Obstacles: the entities in every layer a worm's mask names.
        //The worm with the turn is the one asking, so it is left out.
        DWORD StoppedBy = WormStoppedBy;
        if (Count > 0 && Items[0] && Field<int>(Items[0], EntityKind) == KindWorm) StoppedBy = Field<DWORD>(Items[0], EntityMask);
        for (int Layer = 0; Layer < Layers; ++Layer) {
            if (Layer == LayerLand || !((StoppedBy >> Layer) & 1)) continue;
            BYTE* Entry = Collision + CollisionLayers + Layer * LayerSize;
            int Entities = Field<int>(Entry, LayerCount);
            BYTE** List = Field<BYTE**>(Entry, LayerItems);
            for (int I = 0; I < Entities && I < 256 && V.ObstacleCount < MaxObstacles; ++I) {
                BYTE* Object = List[I];
                if (!Object) continue;
                const int Kind = Field<int>(Object, EntityKind);
                if (Kind == KindWorm && Field<int>(Object, WormTurn)) continue;
                //A worm standing in the one with the turn would leave it no place to stand: the two walk apart freely in the game.
                if (Kind == KindWorm && V.bWorm && MasksOverlap(static_cast<int>(Field<long>(Object, EntityX) >> 16) - static_cast<int>(V.WormX >> 16),
                                                                 static_cast<int>(Field<long>(Object, EntityY) >> 16) - static_cast<int>(V.WormY >> 16)))
                    continue;
                BYTE* Mask = Field<BYTE*>(Object, EntityShape);
                const bool bMasked = Mask && Field<DWORD>(Mask, 0) == ShapeVtable + Delta;
                if (Kind == KindCrate || (Kind != KindMine && !bMasked)) {
                    if (V.PassedCount < MaxPassed) V.Passed[V.PassedCount++] = {bMasked ? Mask : nullptr, static_cast<int>(Field<long>(Object, EntityX) >> 16), static_cast<int>(Field<long>(Object, EntityY) >> 16), -Kind, 0};
                    continue;
                }
                if (Kind == KindMine) {
                    int Range = Field<int>(Object, MineRange);
                    Range = (Range > 0 && Range < 200 ? Range : 48) * MineZonePercent / 100;
                    if (V.HazardCount < MaxHazards)
                        V.Hazards[V.HazardCount++] = {static_cast<int>(Field<long>(Object, EntityX) >> 16), static_cast<int>(Field<long>(Object, EntityY) >> 16), Range, Range, true};
                    //A mine is also solid: a worm can come to rest on one that does not go off, and stands higher than the land there.
                    if (!bMasked) continue;
                }
                V.Obstacles[V.ObstacleCount++] = {Mask, static_cast<int>(Field<long>(Object, EntityX) >> 16), static_cast<int>(Field<long>(Object, EntityY) >> 16), Kind,
                                                  Kind == KindWorm ? Field<int>(Object, WormTeam) * 16 + Field<int>(Object, WormIndex) : 0};
            }
        }
        //Flames: every live one in the entity tree.
        static BYTE* Queue[MaxTree];
        int Head = 0, Tail = 0;
        if (BYTE* Root = Field<BYTE*>(Runtime, RuntimeRoot)) Queue[Tail++] = Root;
        while (Head < Tail) {
            BYTE* Node = Queue[Head++];
            if (Field<int>(Node, EntityKind) == KindFire) {
                if (!Field<int>(Node, FireAlive) || V.HazardCount >= MaxHazards) continue;
                long long Reach = 0x50000 + 15LL * Field<int>(Node, FireSize);
                int Half = static_cast<int>(Reach >> 16) + 1 + HazardMargin, X = Field<long>(Node, FireX) >> 16, Y = Field<long>(Node, FireY) >> 16;
                if (Half < 1 || Half > 64) Half = 24;
                //Rounded out to the grid, so a flame that flickers in place keeps its zone.
                int X0 = (X - Half) & ~(FireGrid - 1), Y0 = (Y - Half) & ~(FireGrid - 1);
                int X1 = (X + Half + FireGrid - 1) & ~(FireGrid - 1), Y1 = (Y + Half + FireGrid - 1) & ~(FireGrid - 1);
                const Nav::FHazard Zone = {(X0 + X1) / 2, (Y0 + Y1) / 2, (X1 - X0) / 2, (Y1 - Y0) / 2, false};
                //Flames burn in heaps: one zone for all that round to the same box.
                if (std::find(V.Hazards, V.Hazards + V.HazardCount, Zone) == V.Hazards + V.HazardCount) V.Hazards[V.HazardCount++] = Zone;
                continue;
            }
            int Children = Field<int>(Node, EntityChildCount);
            BYTE** List = Field<BYTE**>(Node, EntityChildren);
            for (int I = 0; List && I < Children && I < 4096 && Tail < MaxTree; ++I)
                if (List[I]) Queue[Tail++] = List[I];
        }
        *Out = V;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool CopyBits(const FView& V, BYTE* Out) {
    __try {
        memcpy(Out, V.Bits, static_cast<size_t>(V.Stride) * V.H);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SameBits(const FView& V, const BYTE* Copy) {
    __try {
        return memcmp(Copy, V.Bits, static_cast<size_t>(V.Stride) * V.H) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

//Set the land bits an obstacle's mask covers (`Bits` is row 0, with the sky rows before it); false when its shape cannot be read.
bool Stamp(const FObstacle& O, BYTE* Bits, int Stride, int W, int H, int Bpp) {
    __try {
        BYTE* Shape = O.Shape;
        if (Field<int>(Shape, ShapeMasked) != 1) return false;
        int Sw = Field<int>(Shape, ShapeW), Sh = Field<int>(Shape, ShapeH), Cx = Field<int>(Shape, ShapeCx), Cy = Field<int>(Shape, ShapeCy);
        BYTE* Grid = Field<BYTE*>(Shape, ShapeGrids);
        if (!Grid || Sw < 1 || Sh < 1 || Sw > 256 || Sh > 256 || Field<int>(Grid, GridBpp) != 1) return false;
        BYTE* Mask = Field<BYTE*>(Grid, GridBits);
        int MaskStride = Field<int>(Grid, GridStride);
        for (int My = 0; My < Sh; ++My) {
            int Y = O.Y - Cy + My;
            if (Y < -Nav::FMap::Sky || Y >= H) continue;
            BYTE* Row = Bits + static_cast<ptrdiff_t>(Y) * Stride;
            for (int Mx = 0; Mx < Sw; ++Mx) {
                int X = O.X - Cx + Mx;
                if (X < 0 || X >= W || !((Mask[My * MaskStride + (Mx >> 3)] >> (Mx & 7)) & 1)) continue;
                if (Bpp == 1) Row[X >> 3] |= static_cast<BYTE>(1 << (X & 7));
                else Row[X] = 1;
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

//The worm's collision mask as rows of (Dy, Left, Right); 0 when it is not the shape this module knows.
int ReadBodyRows(const FView& V, Nav::FBodyRow* Rows, int Capacity) {
    __try {
        BYTE* Shape = V.WormShape;
        if (!Shape || Field<int>(Shape, ShapeMasked) != 1) return 0;
        int W = Field<int>(Shape, ShapeW), H = Field<int>(Shape, ShapeH);
        int Cx = Field<int>(Shape, ShapeCx), Cy = Field<int>(Shape, ShapeCy);
        BYTE* Grid = Field<BYTE*>(Shape, ShapeGrids);
        if (!Grid || W < 1 || H < 1 || W > 32 || H > Capacity || Field<int>(Grid, GridBpp) != 1 || Field<int>(Grid, GridW) != W) return 0;
        BYTE* Bits = Field<BYTE*>(Grid, GridBits);
        int Stride = Field<int>(Grid, GridStride), Count = 0;
        for (int Y = 0; Y < H; ++Y) {
            int Left = -1, Right = -1, Set = 0;
            for (int X = 0; X < W; ++X) {
                if (!((Bits[Y * Stride + (X >> 3)] >> (X & 7)) & 1)) continue;
                if (Left < 0) Left = X;
                Right = X;
                ++Set;
            }
            if (!Set) continue;
            if (Set != Right - Left + 1) return 0;
            Rows[Count++] = {Y - Cy, Left - Cx, Right - Cx};
        }
        return Count;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

//WA's own test of the worm mask at (X, Y) against the land: 1 touching, 0 clear, -1 could not ask.
int GameTouchesLand(const FView& V, int X, int Y) {
    typedef int (__fastcall* FOverlap)(BYTE* Self, void* Unused, int X, int Y, BYTE* Other, int OtherX, int OtherY);
    __try {
        if (!V.WormShape || !V.LandShape) return -1;
        FOverlap Test = Field<FOverlap*>(V.WormShape, 0)[4];
        return Test(V.WormShape, nullptr, X, Y, V.LandShape, 0, 0) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

bool ReadJump(int Angle, int* Vx, int* Vy) {
    __try {
        const int* Sine = At<int>(SineTable);
        int I = (Angle >> 6) & 0x3FF, Part = (Angle & 0x3F) << 10;
        int S = Sine[I] + Mul16(Sine[I + 1] - Sine[I], Part);
        int C = Sine[I + 0x100] + Mul16(Sine[I + 0x101] - Sine[I + 0x100], Part);
        *Vx = Mul16(JumpSpeed, C);
        *Vy = -Mul16(JumpSpeed, S);
        //The backflip leaves with half as much again sideways and a third more upward.
        if (Angle == JumpAngle[2]) {
            *Vx = *Vx * 3 / 2;
            *Vy = *Vy * 4 / 3;
            return *Vx > 0x2000 && *Vx < JumpSpeed && *Vy < -JumpSpeed && *Vy > -2 * JumpSpeed;
        }
        return *Vx > 0x2000 && *Vx < JumpSpeed && *Vy < -0x2000 && *Vy > -JumpSpeed;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

//An obstacle as other modules get it; the box is the whole of its mask, empty when the shape cannot be read.
FWkNavObstacle Describe(const FObstacle& O) {
    FWkNavObstacle Out = {O.Kind, O.X, O.Y, O.WormId, O.X, O.Y, O.X, O.Y};
    __try {
        int W = Field<int>(O.Shape, ShapeW), H = Field<int>(O.Shape, ShapeH), Cx = Field<int>(O.Shape, ShapeCx), Cy = Field<int>(O.Shape, ShapeCy);
        if (W < 1 || H < 1 || W > 256 || H > 256) return Out;
        Out.Left = O.X - Cx;
        Out.Top = O.Y - Cy;
        Out.Right = Out.Left + W - 1;
        Out.Bottom = Out.Top + H - 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return Out;
}

//Building.

//One finished build: the data, the land bits it came from and the overlay's picture of it.
struct FBuilt {
    BYTE* World = nullptr;
    std::vector<BYTE> Land;           //The land's own bits, to tell when it changes.
    std::vector<FObstacle> Obstacles; //What was stamped on top.
    std::vector<FWkNavObstacle> Stamped; //The same for other modules: kind, place and box.
    std::vector<BYTE> Bits;           //Both together: what the data is built from.
    int Stride = 0, W = 0, H = 0, Bpp = 1;
    Nav::FBody Body;
    Nav::FRules Rules;
    Nav::FMap Map;
    Nav::FAirMesh Air;
    std::vector<uint32_t> Image;
    std::vector<uint32_t> AirImage, PortalImage; //Layers over Image for modes 3 and 4.
    double Ms = 0, AirMs = 0;
    int AirRecut = -1;                      //Tiles of the air mesh cut again, -1 for a whole build.
    bool bWindOnly = false;                 //Only the wind changed: the build before with its parachute links made again.
    std::shared_ptr<const FBuilt> Previous; //The build before, for the worker to carry the air mesh over.
};

std::mutex FinishedLock;
std::unique_ptr<FBuilt> Finished;
std::atomic<bool> bBuilding{false};

//Bytes of sky rows in front of row 0 in a build's stamped bits.
size_t SkyBytes(const FBuilt& B) {
    return static_cast<size_t>(Nav::FMap::Sky) * B.Stride;
}

void BuildWorker(std::unique_ptr<FBuilt> Job) {
    auto Start = std::chrono::steady_clock::now();
    Nav::FGrid Grid;
    Grid.Bits = Job->Bits.data() + SkyBytes(*Job);
    Grid.Sky = Nav::FMap::Sky;
    Grid.Stride = Job->Stride;
    Grid.W = Job->W;
    Grid.H = Job->H;
    Grid.Bpp = Job->Bpp;
    Job->Map.Build(Grid, Job->Body, Job->Rules);
    Nav::Paint(Job->Map, Job->Image);
    Job->Ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Start).count();

    //The air mesh: carried over from the build before and recut only around the land that changed, when the rest is the same.
    Start = std::chrono::steady_clock::now();
    const FBuilt* Old = Job->Previous.get();
    bool bCarry = Old && Old->W == Job->W && Old->H == Job->H && Old->Stride == Job->Stride && Old->Bpp == Job->Bpp && Old->Bits.size() == Job->Bits.size()
                 && Old->Rules.WaterY == Job->Rules.WaterY && Old->Body.Rows.size() == Job->Body.Rows.size() && !Old->Air.Rects.empty() && Old->Air.Margin == AirMargin;
    if (bCarry) {
        Job->Air = Old->Air;
        int X0 = Job->W, Y0 = Job->H, X1 = -1, Y1 = -1;
        for (int Y = -Nav::FMap::Sky; Y < Job->H; ++Y) {
            const BYTE* A = &Job->Bits[static_cast<size_t>(Y + Nav::FMap::Sky) * Job->Stride];
            const BYTE* B = &Old->Bits[static_cast<size_t>(Y + Nav::FMap::Sky) * Job->Stride];
            if (memcmp(A, B, Job->Stride) == 0) continue;
            int First = 0, Last = Job->Stride - 1;
            while (A[First] == B[First]) ++First;
            while (A[Last] == B[Last]) --Last;
            int Scale = Job->Bpp == 1 ? 8 : 1;
            X0 = std::min(X0, First * Scale);
            X1 = std::max(X1, Last * Scale + Scale - 1);
            Y0 = std::min(Y0, Y);
            Y1 = Y;
        }
        //Hazard zones that came or went change the air as well.
        auto Grow = [&](const std::vector<Nav::FHazard>& Mine, const std::vector<Nav::FHazard>& Theirs) {
            for (const Nav::FHazard& Z : Mine) {
                if (std::find(Theirs.begin(), Theirs.end(), Z) != Theirs.end()) continue;
                X0 = std::min(X0, std::max(0, Z.X - Z.Rx));
                X1 = std::max(X1, Z.X + Z.Rx);
                Y0 = std::min(Y0, std::max(0, Z.Y - Z.Ry));
                Y1 = std::max(Y1, std::min(Job->H - 1, Z.Y + Z.Ry));
            }
        };
        Grow(Job->Rules.Hazards, Old->Rules.Hazards);
        Grow(Old->Rules.Hazards, Job->Rules.Hazards);
        Job->AirRecut = X1 >= 0 ? Job->Air.Update(Job->Map, X0, Y0, std::min(X1, Job->W - 1), Y1) : 0;
    } else {
        Job->Air.Build(Job->Map, AirMargin);
    }
    Nav::PaintAir(Job->Air, Job->W, Job->H, Job->AirImage, Job->PortalImage);
    Job->AirMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Start).count();
    Job->Previous.reset();
    {
        std::lock_guard<std::mutex> Hold(FinishedLock);
        Finished = std::move(Job);
    }
    bBuilding = false;
}

//The wind changes every turn and only the parachute links depend on it: a copy of the data with those made again.
void WindWorker(std::shared_ptr<const FBuilt> Old, int Wind) {
    auto Start = std::chrono::steady_clock::now();
    std::unique_ptr<FBuilt> Job(new FBuilt(*Old));
    Job->Previous.reset();
    Job->Rules.Wind = Wind;
    Job->Map.SetWind(Wind);
    Job->bWindOnly = true;
    Job->Ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Start).count();
    {
        std::lock_guard<std::mutex> Hold(FinishedLock);
        Finished = std::move(Job);
    }
    bBuilding = false;
}

void StartWind(std::shared_ptr<const FBuilt> Old, int Wind) {
    bBuilding = true;
    std::thread(WindWorker, std::move(Old), Wind).detach();
}

bool bReportedBody = false;

void StartBuild(const FView& V, std::shared_ptr<const FBuilt> Previous) {
    std::unique_ptr<FBuilt> Job(new FBuilt);
    Job->Previous = std::move(Previous);
    Job->World = V.World;
    Job->Stride = V.Stride;
    Job->W = V.W;
    Job->H = V.H;
    Job->Bpp = V.Bpp;
    Job->Land.resize(static_cast<size_t>(V.Stride) * V.H);
    if (!CopyBits(V, Job->Land.data())) return;
    Job->Bits.assign(SkyBytes(*Job), 0);
    Job->Bits.insert(Job->Bits.end(), Job->Land.begin(), Job->Land.end());
    Job->Obstacles.assign(V.Obstacles, V.Obstacles + V.ObstacleCount);
    for (const FObstacle& O : Job->Obstacles) {
        Stamp(O, Job->Bits.data() + SkyBytes(*Job), V.Stride, V.W, V.H, V.Bpp);
        Job->Stamped.push_back(Describe(O));
        const FWkNavObstacle& Box = Job->Stamped.back();
        //An oil drum holds a worm as land does, so jumps may end on one.
        if (Box.Kind != WkNavKindOilDrum) Job->Rules.Solids.push_back({Box.Left, Box.Top, Box.Right, Box.Bottom});
    }
    //Kept with a negative kind for the records: seen, not stamped.
    for (int I = 0; I < V.PassedCount; ++I) Job->Stamped.push_back(V.Passed[I].Shape ? Describe(V.Passed[I]) : FWkNavObstacle{V.Passed[I].Kind, V.Passed[I].X, V.Passed[I].Y, 0, V.Passed[I].X, V.Passed[I].Y, V.Passed[I].X, V.Passed[I].Y});
    Nav::FBodyRow Rows[32];
    int Count = ReadBodyRows(V, Rows, 32);
    if (Count > 0) Job->Body.Rows.assign(Rows, Rows + Count);
    else Job->Body = Nav::DefaultBody();
    Job->Rules.Gravity = V.Gravity > 0 && V.Gravity < 0x80000 ? V.Gravity : Job->Rules.Gravity;
    Job->Rules.WaterY = V.Water;
    Job->Rules.Wind = V.Wind;
    Job->Rules.Hazards.assign(V.Hazards, V.Hazards + V.HazardCount);
    if (V.TurnSeconds >= 0) Job->Rules.TurnSeconds = V.TurnSeconds;
    bool bOwnJumps = true;
    for (int Kind = 0; Kind < 3; ++Kind) {
        int Vx = 0, Vy = 0;
        if (ReadJump(JumpAngle[Kind], &Vx, &Vy)) {
            Job->Rules.JumpVx[Kind] = Vx;
            Job->Rules.JumpVy[Kind] = Vy;
        } else {
            bOwnJumps = false;
        }
    }
    if (!bReportedBody) {
        bReportedBody = true;
        Logf("worm mask: %d rows %s; gravity 0x%X; jumps (%.3f, %.3f) and (%.3f, %.3f), backflip (%.3f, %.3f) px/frame %s", static_cast<int>(Job->Body.Rows.size()),
             Count > 0 ? "read from the game" : "(built-in copy)", Job->Rules.Gravity, Job->Rules.JumpVx[0] / 65536.0, Job->Rules.JumpVy[0] / 65536.0,
             Job->Rules.JumpVx[1] / 65536.0, Job->Rules.JumpVy[1] / 65536.0, Job->Rules.JumpVx[2] / 65536.0, Job->Rules.JumpVy[2] / 65536.0, bOwnJumps ? "from the game's table" : "(built-in copy)");
    }
    bBuilding = true;
    std::thread(BuildWorker, std::move(Job)).detach();
}

//Overlay state (game thread).

struct FVertex {
    float X, Y, Z, Rhw;
    DWORD Color;
    float U, V;
};
const DWORD VertexFormat = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;

//Something drawn in world coordinates, with sizes in window pixels so it stays readable at any zoom.
enum class EShapeKind {
    Box,   //Corners (X0, Y0)-(X1, Y1), widened by `Size` on every side.
    Line,  //From (X0, Y0) to (X1, Y1), `Size` wide.
    Arrow, //Triangle with its tip at (X0, Y0) pointing along (X1, Y1), `Size` long.
    Dot,   //Square centred on (X0, Y0), `Size` to each side.
};
struct FShape {
    EShapeKind Kind;
    float X0, Y0, X1, Y1, Size;
    DWORD Color;
};

struct FTile {
    IDirect3DTexture9* Texture;
    int X, Y, W, H;
    int Layer; //0 the level, 1 the air's outline, 2 the air mesh's portals.
};

std::shared_ptr<FBuilt> Current;
std::vector<FTile> Tiles;
IDirect3DDevice9* TilesDevice = nullptr;
bool bTilesStale = false;
int TilesLayers = 0; //How many layers the tiles hold.
bool bChecked = false; //The data was compared with the game's own collision test.
Nav::FReach Reach;
bool bReachValid = false;
int ReachX = 0, ReachY = 0, ReachMode = 0;
int FlightPlatform = -2;         //The platform the last logged jet pack query started from.
std::vector<FShape> LevelShapes; //The mesh (edges and their ends) and the drops.
std::vector<FShape> JumpShapes;  //Every jump link, for mode 2.
std::vector<FShape> ReachShapes; //The active worm's reach.
bool bLevelShapesValid = false, bJumpShapesValid = false;
std::vector<FVertex> Vertices;
bool bReportedDraw = false, bReportedTexture = false;

void DropTiles() {
    for (FTile& Tile : Tiles) Tile.Texture->Release();
    Tiles.clear();
    TilesDevice = nullptr;
}

void DropAll() {
    DropTiles();
    Current.reset();
    bReachValid = false;
    bLevelShapesValid = bJumpShapesValid = false;
    LevelShapes.clear();
    JumpShapes.clear();
    ReachShapes.clear();
}

int LayersFor(int Mode) { return Mode == ModeSight ? 0 : Mode >= 4 ? 3 : Mode >= 3 ? 2 : 1; }

void UploadTiles(IDirect3DDevice9* Device) {
    DropTiles();
    bTilesStale = false;
    const FBuilt& B = *Current;
    TilesLayers = LayersFor(DebugMode);
    const std::vector<uint32_t>* Images[3] = {&B.Image, &B.AirImage, &B.PortalImage};
    for (int Layer = 0; Layer < TilesLayers; ++Layer)
    for (int Ty = 0; Ty < B.H; Ty += TileSize) {
        for (int Tx = 0; Tx < B.W; Tx += TileSize) {
            FTile Tile = {nullptr, Tx, Ty, std::min(TileSize, B.W - Tx), std::min(TileSize, B.H - Ty), Layer};
            HRESULT Hr = Device->CreateTexture(Tile.W, Tile.H, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &Tile.Texture, nullptr);
            D3DLOCKED_RECT Locked = {};
            if (SUCCEEDED(Hr)) Hr = Tile.Texture->LockRect(0, &Locked, nullptr, 0);
            if (FAILED(Hr)) {
                if (Tile.Texture) Tile.Texture->Release();
                if (!bReportedTexture) Logf("overlay texture %dx%d failed: 0x%08lX", Tile.W, Tile.H, static_cast<unsigned long>(Hr));
                bReportedTexture = true;
                continue;
            }
            for (int Y = 0; Y < Tile.H; ++Y)
                memcpy(static_cast<BYTE*>(Locked.pBits) + static_cast<size_t>(Y) * Locked.Pitch,
                       &(*Images[Layer])[static_cast<size_t>(Ty + Y) * B.W + Tx], static_cast<size_t>(Tile.W) * 4);
            Tile.Texture->UnlockRect(0);
            Tiles.push_back(Tile);
        }
    }
    TilesDevice = Device;
}

//Rows from a worm's position down to the floor it stands on.
int Foot(const Nav::FMap& Map) {
    int Bottom = 0;
    for (const Nav::FBodyRow& Row : Map.Body.Rows) Bottom = std::max(Bottom, Row.Dy);
    return Bottom + 1;
}

//A line with arrows along it, every `Spacing` world pixels of its length, pointing from start to end.
struct FTrail {
    std::vector<FShape>& Out;
    float Spacing, Width;
    DWORD Color;
    float Since = 0;
    int Arrows = 0;
    void Segment(float X0, float Y0, float X1, float Y1) {
        float Dx = X1 - X0, Dy = Y1 - Y0, Length = sqrtf(Dx * Dx + Dy * Dy);
        if (Length < 0.01f) return;
        Out.push_back({EShapeKind::Line, X0, Y0, X1, Y1, Width, Color});
        for (float At = Spacing - Since; At <= Length; At += Spacing) {
            Out.push_back({EShapeKind::Arrow, X0 + Dx * At / Length, Y0 + Dy * At / Length, Dx, Dy, ArrowSize, Color});
            ++Arrows;
        }
        Since = fmodf(Since + Length, Spacing);
    }
    //A short trail still shows its direction once.
    void Finish(float X0, float Y0, float X1, float Y1) {
        if (!Arrows) Out.push_back({EShapeKind::Arrow, (X0 + X1) / 2, (Y0 + Y1) / 2, X1 - X0, Y1 - Y0, ArrowSize, Color});
    }
};

//A drop: straight down from the platform's end to the floor below, with downward triangles.
void AddDrop(const Nav::FMap& Map, const Nav::FLink& Link, DWORD Color, std::vector<FShape>& Out) {
    float X = Link.X1 + 0.5f, Top = Link.Y0 + Foot(Map) + 0.5f, Bottom = Link.Y1 + Foot(Map) + 0.5f;
    if (Bottom - Top < 1.0f) return;
    FTrail Trail = {Out, DropSpacing, LinkWidth, Color};
    Trail.Since = DropSpacing / 2;
    Trail.Segment(X, Top, X, Bottom);
    Trail.Finish(X, Top, X, Bottom);
}

//A parachute drop: straight down to where it opens, then the drift to the landing.
void AddChute(const Nav::FMap& Map, const Nav::FLink& Link, DWORD Color, std::vector<FShape>& Out) {
    Nav::FPoint Landing, Open;
    int Frames = 0;
    std::vector<Nav::FPoint> Path;
    if (!Map.Chute(Link.X0 + Link.Dir, Link.Y0, &Landing, &Frames, &Open, &Path)) return;
    Path.push_back(Landing);
    const float Lift = Foot(Map) + 0.5f;
    FTrail Trail = {Out, DropSpacing, LinkWidth, Color};
    Trail.Since = DropSpacing / 2;
    float X = Link.X0 + Link.Dir + 0.5f, Y = Link.Y0 + Lift;
    for (const Nav::FPoint& P : Path) {
        Trail.Segment(X, Y, P.X + 0.5f, P.Y + Lift);
        X = P.X + 0.5f;
        Y = P.Y + Lift;
    }
}

//A jump: the path of the worm's feet, with arrows from take-off to landing.
void AddJump(const Nav::FMap& Map, const Nav::FLink& Link, DWORD Color, std::vector<FShape>& Out) {
    std::vector<Nav::FPoint> Path;
    Nav::FPoint Landing;
    if (!Map.Jump(Link.X0, Link.Y0, Link.Dir, Nav::JumpIndex(Link.Kind), &Landing, &Path)) return;
    Path.push_back(Landing);
    const float Lift = Foot(Map) + 0.5f;
    FTrail Trail = {Out, JumpSpacing, LinkWidth, Color};
    Trail.Since = JumpSpacing / 2;
    float X = Link.X0 + 0.5f, Y = Link.Y0 + Lift;
    for (const Nav::FPoint& P : Path) {
        Trail.Segment(X, Y, P.X + 0.5f, P.Y + Lift);
        X = P.X + 0.5f;
        Y = P.Y + Lift;
    }
    Trail.Finish(Link.X0 + 0.5f, Link.Y0 + Lift, X, Y);
}

//The mesh: edges as lines a little above the floor, their ends as dots, and every drop.
void UpdateLevelShapes() {
    if (bLevelShapesValid) return;
    bLevelShapesValid = true;
    LevelShapes.clear();
    const Nav::FMap& Map = Current->Map;
    const float Lift = Foot(Map) + 0.5f - MeshLift;
    for (const Nav::FLink& Link : Map.Links)
        if ((Link.Kind == Nav::ELinkKind::Fall || Link.Kind == Nav::ELinkKind::LethalFall) && !Map.Platforms[Link.From].bWet)
            AddDrop(Map, Link, Link.Kind == Nav::ELinkKind::Fall ? ColorDrop : ColorLethalDrop, LevelShapes);
    for (const Nav::FLink& Link : Map.Links)
        if (Link.Kind == Nav::ELinkKind::Parachute && !Map.Platforms[Link.From].bWet) AddChute(Map, Link, ColorChuteDrop, LevelShapes);
    //Ground by the water or in a hazard zone has no mesh: it is only there for a worm that already stands on it.
    for (const Nav::FEdge& Edge : Map.Edges)
        if (!Map.Platforms[Edge.Platform].bWet) LevelShapes.push_back({EShapeKind::Line, Edge.X0 + 0.5f, Edge.Y0 + Lift, Edge.X1 + 0.5f, Edge.Y1 + Lift, MeshWidth, Nav::AreaColor(Map, Edge.Area)});
    for (const Nav::FPlatform& P : Map.Platforms) {
        if (P.bWet) continue;
        for (int I = P.Edges; I < P.Edges + P.EdgeCount; ++I) {
            const Nav::FEdge& Edge = Map.Edges[I];
            LevelShapes.push_back({EShapeKind::Dot, Edge.X0 + 0.5f, Edge.Y0 + Lift, 0, 0, VertexHalf, ColorVertex});
            if (I + 1 == P.Edges + P.EdgeCount) LevelShapes.push_back({EShapeKind::Dot, Edge.X1 + 0.5f, Edge.Y1 + Lift, 0, 0, VertexHalf, ColorVertex});
        }
    }
}

Nav::FJetpack LastJet; //As the last frame's view gave it.

Nav::FJetpack JetOf(const FView& V) {
    Nav::FJetpack Jet;
    if (V.JetFuel >= 0) Jet.Fuel = V.JetFuel << 16;
    if (V.JetSpeed > 0) {
        Jet.MaxSpeed = V.JetSpeed;
        Jet.Cruise = V.JetSpeed / 2;
    }
    return Jet;
}

void UpdateReach(const FView& V) {
    const Nav::FMap& Map = Current->Map;
    int X = V.WormX >> 16, Y = V.WormY >> 16;
    int Mode = DebugMode;
    if (bReachValid && X == ReachX && Y == ReachY && Mode == ReachMode) return;
    bReachValid = true;
    ReachX = X;
    ReachY = Y;
    ReachMode = Mode;
    Nav::FAccess Acc;
    double AccessMs = 0;
    Nav::FJetpack Jet = JetOf(V);
    if (Mode == 3 || Mode == 4) {
        auto Start = std::chrono::steady_clock::now();
        Acc = Nav::Access(Map, Current->Air, X, Y, Jet);
        AccessMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Start).count();
        Reach = Acc.Reach;
    } else {
        Reach = Nav::Reach(Map, X, Y);
    }
    ReachShapes.clear();
    const int Floor = Foot(Map);
    if (Mode == ModeSight) {
        //Only the ground the worm gets to, by whether an enemy sees a worm standing there.
        std::vector<Nav::FPoint> Eyes(V.Eyes, V.Eyes + V.EyeCount);
        auto Start = std::chrono::steady_clock::now();
        Nav::FExposure Seen = Nav::Exposure(Map, &Current->Air, Reach, Eyes, SightStep);
        double Ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Start).count();
        for (const Nav::FExposedSpan& Span : Seen.Spans) {
            const Nav::FPlatform& P = Map.Platforms[Span.Platform];
            for (int Col = Span.X0; Col <= Span.X1;) {
                int End = Col;
                while (End + 1 <= Span.X1 && Map.PlatformY(P, End + 1) == Map.PlatformY(P, Col)) ++End;
                float Py = static_cast<float>(Map.PlatformY(P, Col) + Floor);
                ReachShapes.push_back({EShapeKind::Box, static_cast<float>(Col), Py, End + 1.0f, Py + 1.0f, 1.0f, Span.bSeen ? ColorSeen : ColorHidden});
                Col = End + 1;
            }
        }
        for (const Nav::FPoint& Eye : Eyes) ReachShapes.push_back({EShapeKind::Dot, Eye.X + 0.5f, Eye.Y + 0.5f, 0, 0, VertexHalf * 2, ColorEye});
        if (Reach.Start != FlightPlatform) {
            FlightPlatform = Reach.Start;
            Logf("exposure from %d,%d (platform %d): %d enemies, %d columns in view, %d hidden; %d positions tested with %d lines (%d land pixels, %d rectangles) in %.2f ms",
                 X, Y, Reach.Start, V.EyeCount, Seen.SeenColumns, Seen.HiddenColumns, Seen.Samples, Seen.Cost.Lines, Seen.Cost.Pixels, Seen.Cost.Rects, Ms);
        }
        return;
    }
    //The floor under the standing positions of a platform that `From` gets to in time, thickened.
    auto AddFloor = [&](const Nav::FReach& From, int Id, DWORD Color) {
        const Nav::FPlatform& P = Map.Platforms[Id];
        for (int I = 0; I < P.Count;) {
            if (From.FramesAt(Map, Id, P.X0 + I) < 0) {
                ++I;
                continue;
            }
            int End = I;
            while (End + 1 < P.Count && Map.Ys[P.Ys + End + 1] == Map.Ys[P.Ys + I] && From.FramesAt(Map, Id, P.X0 + End + 1) >= 0) ++End;
            float Py = static_cast<float>(Map.Ys[P.Ys + I] + Floor);
            ReachShapes.push_back({EShapeKind::Box, static_cast<float>(P.X0 + I), Py, P.X0 + End + 1.0f, Py + 1.0f, 1.0f, Color});
            I = End + 1;
        }
    };
    for (int Id = 0; Id < static_cast<int>(Map.Platforms.size()); ++Id) {
        if (Reach.Via[Id] == -2) continue;
        DWORD Color = ColorReach[Reach.Need[Id] == Nav::ELinkKind::Walk ? 0 : Reach.Need[Id] == Nav::ELinkKind::Fall ? 1 : 2];
        AddFloor(Reach, Id, Color);
        if (Reach.Via[Id] < 0) continue;
        const Nav::FLink& Link = Map.Links[Reach.Via[Id]];
        if (Link.Kind == Nav::ELinkKind::Fall) AddDrop(Map, Link, ColorReach[1], ReachShapes);
        if (Nav::IsJump(Link.Kind)) AddJump(Map, Link, ColorReach[2], ReachShapes);
    }
    if (Mode == 3 || Mode == 4) {
        //Ground only the jet pack reaches, and the flight to each area it lands in.
        const Nav::FFlight& Fl = Acc.Flight;
        for (int Id = 0; Id < static_cast<int>(Map.Platforms.size()); ++Id)
            if (Acc.AirReach.Via[Id] != -2 && Reach.Via[Id] == -2) AddFloor(Acc.AirReach, Id, ColorAirFloor);
        int Direct = 0, Only = 0;
        for (const Nav::FAreaAccess& A : Acc.Air) {
            Only += !A.bByGround;
            if (!A.bDirect) continue;
            ++Direct;
            if (A.Area == Acc.Area || Fl.PlatformCost[A.Platform] < 0) continue;
            std::vector<Nav::FPoint> Path = Nav::FlyPath(Current->Air, Fl, A.Platform);
            FTrail Trail = {ReachShapes, FlightSpacing, LinkWidth, ColorAirPath};
            Trail.Since = FlightSpacing / 2;
            for (size_t K = 1; K < Path.size(); ++K)
                Trail.Segment(Path[K - 1].X / 2.0f + 0.5f, Path[K - 1].Y / 2.0f + 0.5f, Path[K].X / 2.0f + 0.5f, Path[K].Y / 2.0f + 0.5f);
        }
        if (Acc.Platform != FlightPlatform) {
            FlightPlatform = Acc.Platform;
            Logf("access from %d,%d (platform %d): %d areas by ground, %d with the jet pack (%d landed in, %d by jet pack only), fuel %d, speed cap %.2f, time limit %d s, query %.2f ms",
                 X, Y, Acc.Platform, static_cast<int>(Acc.Ground.size()), static_cast<int>(Acc.Air.size()), Direct, Only, Jet.Fuel >> 16, Jet.MaxSpeed / 65536.0, Map.Rules.TurnSeconds, AccessMs);
        }
    }
    //The worm's mask outline, so the data's idea of where it is can be compared with the picture.
    int Left = 0, Right = 0, Top = 0, Bottom = 0;
    for (const Nav::FBodyRow& Row : Map.Body.Rows) {
        Left = std::min(Left, Row.Left);
        Right = std::max(Right, Row.Right);
        Top = std::min(Top, Row.Dy);
        Bottom = std::max(Bottom, Row.Dy);
    }
    float X0 = static_cast<float>(X + Left), X1 = X + Right + 1.0f, Y0 = static_cast<float>(Y + Top), Y1 = Y + Bottom + 1.0f;
    ReachShapes.push_back({EShapeKind::Box, X0, Y0, X1, Y0, 0.5f, ColorWorm});
    ReachShapes.push_back({EShapeKind::Box, X0, Y1, X1, Y1, 0.5f, ColorWorm});
    ReachShapes.push_back({EShapeKind::Box, X0, Y0, X0, Y1, 0.5f, ColorWorm});
    ReachShapes.push_back({EShapeKind::Box, X1, Y0, X1, Y1, 0.5f, ColorWorm});
}

void UpdateJumpShapes() {
    if (bJumpShapesValid) return;
    bJumpShapesValid = true;
    JumpShapes.clear();
    for (const Nav::FLink& Link : Current->Map.Links)
        if (Nav::IsJump(Link.Kind) && !Current->Map.Platforms[Link.From].bWet) AddJump(Current->Map, Link, ColorAllJumps, JumpShapes);
}

//Compare our "worm fits here" with WA's collision test at scattered positions, in and around the map.
void SelfCheck(const FView& V) {
    const Nav::FMap& Map = Current->Map;
    unsigned Seed = 12345;
    int Asked = 0, WrongInside = 0, WrongOutside = 0, Shown = 0;
    for (int I = 0; I < 20000; ++I) {
        Seed = Seed * 0x19660D + 0x3C6EF35F;
        int X = static_cast<int>((Seed >> 8) % static_cast<unsigned>(Map.W + 40)) - 20;
        Seed = Seed * 0x19660D + 0x3C6EF35F;
        int Y = static_cast<int>((Seed >> 8) % static_cast<unsigned>(Map.H + 40)) - 20;
        //The game is asked about the land alone, so stay away from the obstacles stamped into our copy.
        bool bNearObstacle = false;
        for (const FObstacle& O : Current->Obstacles) bNearObstacle = bNearObstacle || (abs(O.X - X) < 48 && abs(O.Y - Y) < 48);
        if (bNearObstacle) continue;
        int Touches = GameTouchesLand(V, X, Y);
        if (Touches < 0) break;
        ++Asked;
        if ((Touches == 0) == Map.IsFree(X, Y)) continue;
        bool bInside = X >= 0 && Y >= 0 && X < Map.W && Y < Map.H;
        ++(bInside ? WrongInside : WrongOutside);
        if (Shown++ < 5) Logf("  differs at %d,%d: the game says %s", X, Y, Touches ? "touching" : "clear");
    }
    if (!Asked) Logf("self check: could not ask the game");
    else Logf("self check against WA's collision test: %d positions, %d differ inside the map, %d outside", Asked, WrongInside, WrongOutside);
}

void LogBuild() {
    const Nav::FMap& Map = Current->Map;
    int Standing = 0, Kinds[Nav::ELinkKind::Count] = {}, Closed = 0, Largest = 0;
    if (Current->bWindOnly) {
        int Chutes = 0;
        for (const Nav::FLink& Link : Map.Links) Chutes += Link.Kind == Nav::ELinkKind::Parachute;
        Logf("wind %.4f: %d parachute drops made again in %.1f ms", Map.Rules.Wind / 65536.0, Chutes, Current->Ms);
        return;
    }
    for (BYTE Cell : Map.Cells)
        if (Cell & Nav::ECell::Stand) ++Standing;
    for (const Nav::FLink& Link : Map.Links) ++Kinds[Link.Kind];
    for (const Nav::FArea& Area : Map.Areas) {
        if (Area.Closed()) ++Closed;
        Largest = std::max(Largest, Area.Length);
    }
    int Mines = 0;
    for (const Nav::FHazard& Z : Current->Rules.Hazards) Mines += Z.bDiamond;
    Logf("built %dx%d with %d obstacles and %d hazard zones (%d mines, the rest flames) in %.1f ms: %d standing cells, %d platforms, %d edges, %d areas (%d closed, largest %d px), links: %d step, %d drop, %d jump, %d high jump, %d backflip, %d lethal drop, %d parachute drop (wind %.4f); safe drop %d px",
         Map.W, Map.H, static_cast<int>(Current->Obstacles.size()), static_cast<int>(Current->Rules.Hazards.size()), Mines, Current->Ms, Standing, static_cast<int>(Map.Platforms.size()), static_cast<int>(Map.Edges.size()), static_cast<int>(Map.Areas.size()), Closed, Largest,
         Kinds[Nav::ELinkKind::Walk], Kinds[Nav::ELinkKind::Fall], Kinds[Nav::ELinkKind::Jump], Kinds[Nav::ELinkKind::JumpUp], Kinds[Nav::ELinkKind::Backflip], Kinds[Nav::ELinkKind::LethalFall], Kinds[Nav::ELinkKind::Parachute], Map.Rules.Wind / 65536.0, Map.MaxFall);
    const Nav::FAirMesh& Air = Current->Air;
    if (Current->AirRecut < 0)
        Logf("air mesh built in %.1f ms: %d rectangles, %d portals in %d tiles", Current->AirMs, static_cast<int>(Air.Rects.size()), static_cast<int>(Air.Portals.size()), Air.Cols * Air.Rows);
    else
        Logf("air mesh updated in %.2f ms: %d of %d tiles cut again; %d rectangles, %d portals", Current->AirMs, Current->AirRecut, Air.Cols * Air.Rows,
             static_cast<int>(Air.Rects.size()), static_cast<int>(Air.Portals.size()));
}

//Drawing.

void AddQuad(float X0, float Y0, float X1, float Y1, DWORD Color) {
    const FVertex Corners[4] = {
        {X0 - 0.5f, Y0 - 0.5f, 0.0f, 1.0f, Color, 0.0f, 0.0f},
        {X1 - 0.5f, Y0 - 0.5f, 0.0f, 1.0f, Color, 1.0f, 0.0f},
        {X0 - 0.5f, Y1 - 0.5f, 0.0f, 1.0f, Color, 0.0f, 1.0f},
        {X1 - 0.5f, Y1 - 0.5f, 0.0f, 1.0f, Color, 1.0f, 1.0f},
    };
    const int Order[6] = {0, 1, 2, 2, 1, 3};
    for (int I : Order) Vertices.push_back(Corners[I]);
}

void AddTriangle(float Ax, float Ay, float Bx, float By, float Cx, float Cy, DWORD Color) {
    Vertices.push_back({Ax - 0.5f, Ay - 0.5f, 0.0f, 1.0f, Color, 0.0f, 0.0f});
    Vertices.push_back({Bx - 0.5f, By - 0.5f, 0.0f, 1.0f, Color, 0.0f, 0.0f});
    Vertices.push_back({Cx - 0.5f, Cy - 0.5f, 0.0f, 1.0f, Color, 0.0f, 0.0f});
}

void Flush(IDirect3DDevice9* Device) {
    const UINT Step = 30000;
    for (size_t First = 0; First < Vertices.size(); First += Step) {
        UINT Count = static_cast<UINT>(std::min<size_t>(Step, Vertices.size() - First));
        Device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, Count / 3, &Vertices[First], sizeof(FVertex));
    }
    Vertices.clear();
}

//Draw onto `Target`: `Scale` target pixels per world pixel, `Thin` window pixels per target pixel, camera at (CentreX, CentreY).
void Draw(IDirect3DDevice9* Device, IDirect3DSurface9* Target, const FView& V, float Scale, float Thin, float CentreX, float CentreY, int ClipW, int ClipH) {
    IDirect3DStateBlock9* Saved = nullptr;
    if (FAILED(Device->CreateStateBlock(D3DSBT_ALL, &Saved)) || !Saved) return;
    IDirect3DSurface9* OldTarget = nullptr;
    IDirect3DSurface9* OldDepth = nullptr;
    Device->GetRenderTarget(0, &OldTarget);
    Device->GetDepthStencilSurface(&OldDepth);
    Device->SetRenderTarget(0, Target);
    Device->SetDepthStencilSurface(nullptr);
    D3DVIEWPORT9 Viewport = {0, 0, static_cast<DWORD>(ClipW), static_cast<DWORD>(ClipH), 0.0f, 1.0f};
    Device->SetViewport(&Viewport);
    if (SUCCEEDED(Device->BeginScene())) {
        Device->SetVertexShader(nullptr);
        Device->SetPixelShader(nullptr);
        Device->SetFVF(VertexFormat);
        const DWORD States[][2] = {
            {D3DRS_ZENABLE, FALSE}, {D3DRS_ZWRITEENABLE, FALSE}, {D3DRS_CULLMODE, D3DCULL_NONE}, {D3DRS_LIGHTING, FALSE},
            {D3DRS_ALPHABLENDENABLE, TRUE}, {D3DRS_SRCBLEND, D3DBLEND_SRCALPHA}, {D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA},
            {D3DRS_BLENDOP, D3DBLENDOP_ADD}, {D3DRS_SEPARATEALPHABLENDENABLE, FALSE}, {D3DRS_ALPHATESTENABLE, FALSE},
            {D3DRS_FOGENABLE, FALSE}, {D3DRS_STENCILENABLE, FALSE}, {D3DRS_SCISSORTESTENABLE, FALSE}, {D3DRS_COLORWRITEENABLE, 0xF},
            {D3DRS_SRGBWRITEENABLE, FALSE}, {D3DRS_FILLMODE, D3DFILL_SOLID}, {D3DRS_CLIPPLANEENABLE, 0},
            //Without this Direct3D clips every vertex on the CPU, which cost 7 ms a frame for 20000 vertices.
            {D3DRS_CLIPPING, FALSE},
        };
        for (const DWORD* State : States) Device->SetRenderState(static_cast<D3DRENDERSTATETYPE>(State[0]), State[1]);
        Device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        Device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        Device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        Device->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
        Device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
        Device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
        Device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        Device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
        DWORD Filter = Scale >= 1.0f ? D3DTEXF_POINT : D3DTEXF_LINEAR;
        Device->SetSamplerState(0, D3DSAMP_MINFILTER, Filter);
        Device->SetSamplerState(0, D3DSAMP_MAGFILTER, Filter);
        Device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        Device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        Device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        Device->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);

        const float CameraX = V.CameraX / 65536.0f, CameraY = V.CameraY / 65536.0f;
        auto ToX = [&](float World) { return (World - CameraX) * Scale + CentreX; };
        auto ToY = [&](float World) { return (World - CameraY) * Scale + CentreY; };

        //The level layer: one texel per world pixel.
        Device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        Device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
        const int Shown = LayersFor(DebugMode);
        for (const FTile& Tile : Tiles) {
            if (Tile.Layer >= Shown) continue;
            float X0 = ToX(static_cast<float>(Tile.X)), Y0 = ToY(static_cast<float>(Tile.Y));
            float X1 = ToX(static_cast<float>(Tile.X + Tile.W)), Y1 = ToY(static_cast<float>(Tile.Y + Tile.H));
            if (X1 < 0 || Y1 < 0 || X0 > ClipW || Y0 > ClipH) continue;
            Device->SetTexture(0, Tile.Texture);
            AddQuad(X0, Y0, X1, Y1, 0xFFFFFFFF);
            Flush(Device);
        }

        //Shapes: the mesh and drops, every jump in mode 2, then the active worm's reach on top.
        Device->SetTexture(0, nullptr);
        Device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
        Device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
        const float Pixel = 1.0f / Thin, Margin = 16.0f;
        const bool bSightOnly = DebugMode == ModeSight;
        const std::vector<FShape>* Lists[3] = {bSightOnly ? nullptr : &LevelShapes, DebugMode >= 2 && !bSightOnly ? &JumpShapes : nullptr, V.bWorm ? &ReachShapes : nullptr};
        for (const std::vector<FShape>* List : Lists) {
            if (!List) continue;
            for (const FShape& Shape : *List) {
                float X0 = ToX(Shape.X0), Y0 = ToY(Shape.Y0), Size = Shape.Size * Pixel;
                if (Shape.Kind == EShapeKind::Arrow || Shape.Kind == EShapeKind::Dot) {
                    if (X0 < -Margin || Y0 < -Margin || X0 > ClipW + Margin || Y0 > ClipH + Margin) continue;
                    if (Shape.Kind == EShapeKind::Dot) {
                        AddQuad(X0 - Size, Y0 - Size, X0 + Size, Y0 + Size, Shape.Color);
                        continue;
                    }
                    float Length = sqrtf(Shape.X1 * Shape.X1 + Shape.Y1 * Shape.Y1);
                    if (Length < 0.0001f) continue;
                    float Dx = Shape.X1 / Length * Size, Dy = Shape.Y1 / Length * Size;
                    //The tip sits half a length ahead of the anchor so the triangle is centred on the line.
                    float Tx = X0 + Dx / 2, Ty = Y0 + Dy / 2, Bx = X0 - Dx / 2, By = Y0 - Dy / 2;
                    AddTriangle(Tx, Ty, Bx - Dy * 0.6f, By + Dx * 0.6f, Bx + Dy * 0.6f, By - Dx * 0.6f, Shape.Color);
                    continue;
                }
                float X1 = ToX(Shape.X1), Y1 = ToY(Shape.Y1);
                if (std::max(X0, X1) < -Margin || std::max(Y0, Y1) < -Margin || std::min(X0, X1) > ClipW + Margin || std::min(Y0, Y1) > ClipH + Margin) continue;
                if (Shape.Kind == EShapeKind::Box) {
                    AddQuad(X0 - Size, Y0 - Size, X1 + Size, Y1 + Size, Shape.Color);
                    continue;
                }
                float Dx = X1 - X0, Dy = Y1 - Y0, Length = sqrtf(Dx * Dx + Dy * Dy);
                if (Length < 0.0001f) continue;
                float Nx = -Dy / Length * Size / 2, Ny = Dx / Length * Size / 2;
                AddTriangle(X0 + Nx, Y0 + Ny, X1 + Nx, Y1 + Ny, X0 - Nx, Y0 - Ny, Shape.Color);
                AddTriangle(X0 - Nx, Y0 - Ny, X1 + Nx, Y1 + Ny, X1 - Nx, Y1 - Ny, Shape.Color);
            }
        }
        Flush(Device);
        Device->EndScene();
    }
    Device->SetRenderTarget(0, OldTarget);
    Device->SetDepthStencilSurface(OldDepth);
    if (OldTarget) OldTarget->Release();
    if (OldDepth) OldDepth->Release();
    Saved->Apply();
    Saved->Release();
}

//Window pixels per pixel of WA's frame: wkZoom stretches the frame after us (1 without it).
float ZoomStretch(int LogicalW) {
    struct FWkZoomFrame { int bActive, WindowW, WindowH, LogicalW, LogicalH; };
    static void (__cdecl* GetFrame)(FWkZoomFrame*) = nullptr;
    static bool bLooked = false;
    if (!bLooked) {
        bLooked = true;
        if (HMODULE Zoom = GetModuleHandleA("wkZoom.dll")) GetFrame = reinterpret_cast<void (__cdecl*)(FWkZoomFrame*)>(GetProcAddress(Zoom, "wkZoom_GetFrame"));
    }
    FWkZoomFrame Zoom = {};
    if (GetFrame) GetFrame(&Zoom);
    if (!Zoom.bActive || Zoom.WindowW < 2 || Zoom.LogicalW != LogicalW) return 1.0f;
    return static_cast<float>(Zoom.WindowW) / Zoom.LogicalW;
}

void PollKey() {
    static bool bWasDown = false;
    bool bDown = (GetAsyncKeyState('N') & 0x8000) && (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(VK_SHIFT) & 0x8000);
    if (bDown && !bWasDown) {
        DWORD Owner = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &Owner);
        if (Owner == GetCurrentProcessId()) {
            DebugMode = (DebugMode + 1) % (MaxMode + 1);
            Logf("debug overlay mode %d", DebugMode.load());
        }
    }
    bWasDown = bDown;
}

//Once per presented frame, on the game's thread; `Target` is WA's finished frame.
void Frame(IDirect3DDevice9* Device, IDirect3DSurface9* Target) {
    PollKey();
    FView V;
    if ((DebugMode <= 0 && !bWanted) || !ReadView(&V)) {
        if (Current || !Tiles.empty()) DropAll();
        bDataFresh = false;
        return;
    }
    LastJet = JetOf(V);
    if (TilesDevice && TilesDevice != Device) DropTiles();

    {
        std::lock_guard<std::mutex> Hold(FinishedLock);
        if (Finished) {
            std::unique_ptr<FBuilt> Done = std::move(Finished);
            if (Done->World == V.World && Done->W == V.W && Done->H == V.H && Done->Stride == V.Stride) {
                Current = std::shared_ptr<FBuilt>(std::move(Done));
                bTilesStale = true;
                bReachValid = false;
                FlightPlatform = -2;
                bLevelShapesValid = bJumpShapesValid = false;
            }
        }
    }
    bool bFits = Current && Current->World == V.World && Current->W == V.W && Current->H == V.H && Current->Stride == V.Stride;
    if (Current && !bFits) DropAll();
    bool bFresh = bFits && SameBits(V, Current->Land.data()) && static_cast<int>(Current->Obstacles.size()) == V.ObstacleCount
                 && std::equal(Current->Obstacles.begin(), Current->Obstacles.end(), V.Obstacles)
                 && static_cast<int>(Current->Rules.Hazards.size()) == V.HazardCount && std::equal(Current->Rules.Hazards.begin(), Current->Rules.Hazards.end(), V.Hazards);
    const bool bWind = bFits && Current->Rules.Wind != V.Wind;
    if (!bBuilding) {
        if (!bFresh) StartBuild(V, bFits ? Current : nullptr);
        else if (bWind) StartWind(Current, V.Wind);
    }
    bFresh = bFresh && !bWind;
    bDataFresh = bFresh;
    if (!Current) return;
    if (DebugMode <= 0) {
        if (bTilesStale) {
            LogBuild();
            bTilesStale = false;
        }
        if (!Tiles.empty()) DropTiles();
        return;
    }

    if (bTilesStale) {
        LogBuild();
        UploadTiles(Device);
    } else if (LayersFor(DebugMode) > TilesLayers) {
        UploadTiles(Device);
    }
    if (bFresh && !bChecked) {
        bChecked = true;
        SelfCheck(V);
    }
    if (V.bWorm) UpdateReach(V);
    UpdateLevelShapes();
    if (DebugMode >= 2 && DebugMode != ModeSight) UpdateJumpShapes();

    D3DSURFACE_DESC Desc = {};
    if (FAILED(Target->GetDesc(&Desc)) || !Desc.Width || !Desc.Height) return;
    int ClipW = std::min<int>(V.LogicalW, Desc.Width), ClipH = std::min<int>(V.LogicalH, Desc.Height);
    float Thin = ZoomStretch(V.LogicalW);
    if (!bReportedDraw) {
        bReportedDraw = true;
        Logf("overlay drawing: frame %ux%u, logical %dx%d, stretch %.2f", Desc.Width, Desc.Height, V.LogicalW, V.LogicalH, Thin);
    }
    Draw(Device, Target, V, 1.0f, Thin, ClipW / 2.0f, ClipH / 2.0f, ClipW, ClipH);
}

//Direct3D 9 hooks.

typedef HRESULT (STDMETHODCALLTYPE* FPresentFn)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
typedef HRESULT (STDMETHODCALLTYPE* FCreateDeviceFn)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
typedef IDirect3D9* (WINAPI* FCreateFn)(UINT);
typedef FARPROC (WINAPI* FGetProcAddressFn)(HMODULE, LPCSTR);
typedef BOOL (WINAPI* FPeekMessageFn)(LPMSG, HWND, UINT, UINT, UINT);
const int SlotCreateDevice = 16, SlotPresent = 17;

void** D3dVtable = nullptr;
void** DeviceVtable = nullptr;
void** SeenDeviceVtable = nullptr; //A device exists; its Present is hooked from the message loop.
FPresentFn OriginalPresent = nullptr;
FCreateDeviceFn OriginalCreateDevice = nullptr;
FCreateFn RealCreate = nullptr;
FGetProcAddressFn NextGetProcAddress = GetProcAddress;
FPeekMessageFn NextPeekMessageA = PeekMessageA;
bool bInside = false;

bool PatchSlots(void** Slots, int Count, void** Replacements, void** Originals) {
    DWORD Old = 0;
    if (!VirtualProtect(Slots, Count * sizeof(void*), PAGE_READWRITE, &Old)) return false;
    for (int I = 0; I < Count; ++I) {
        Originals[I] = Slots[I];
        Slots[I] = Replacements[I];
    }
    DWORD Ignored = 0;
    VirtualProtect(Slots, Count * sizeof(void*), Old, &Ignored);
    return true;
}

//Runs before wkZoom's present, so the overlay is drawn on WA's frame and stretched with it.
HRESULT STDMETHODCALLTYPE PresentHook(IDirect3DDevice9* Device, const RECT* Src, const RECT* Dst, HWND Window, const RGNDATA* Dirty) {
    if (!bInside) {
        bInside = true;
        IDirect3DSurface9* Target = nullptr;
        if (SUCCEEDED(Device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &Target)) && Target) {
            Frame(Device, Target);
            Target->Release();
        }
        bInside = false;
    }
    return OriginalPresent(Device, Src, Dst, Window, Dirty);
}

//The hook goes in late, from the message loop, so that it sits in front of the other modules' present hooks.
BOOL WINAPI HookPeekMessageA(LPMSG Msg, HWND Window, UINT Min, UINT Max, UINT Remove) {
    if (SeenDeviceVtable && !DeviceVtable) {
        void* Replacement = reinterpret_cast<void*>(&PresentHook);
        void* Original = nullptr;
        if (PatchSlots(&SeenDeviceVtable[SlotPresent], 1, &Replacement, &Original)) {
            OriginalPresent = reinterpret_cast<FPresentFn>(Original);
            DeviceVtable = SeenDeviceVtable;
            Logf("Direct3D 9 device hooked");
        } else {
            SeenDeviceVtable = nullptr;
        }
    }
    return NextPeekMessageA(Msg, Window, Min, Max, Remove);
}

void HookDevice(IDirect3DDevice9* Device) {
    if (!DeviceVtable) SeenDeviceVtable = *reinterpret_cast<void***>(Device);
}

HRESULT STDMETHODCALLTYPE CreateDeviceHook(IDirect3D9* D3d, UINT Adapter, D3DDEVTYPE Type, HWND Focus, DWORD Flags,
                                             D3DPRESENT_PARAMETERS* Pp, IDirect3DDevice9** Out) {
    HRESULT Hr = OriginalCreateDevice(D3d, Adapter, Type, Focus, Flags, Pp, Out);
    if (SUCCEEDED(Hr) && Out && *Out) HookDevice(*Out);
    return Hr;
}

IDirect3D9* WINAPI HookDirect3DCreate9(UINT Sdk) {
    IDirect3D9* D3d = RealCreate ? RealCreate(Sdk) : nullptr;
    if (!D3d) return D3d;
    void** Vtable = *reinterpret_cast<void***>(D3d);
    if (!D3dVtable) {
        void* Replacement = reinterpret_cast<void*>(&CreateDeviceHook);
        void* Original = nullptr;
        if (PatchSlots(&Vtable[SlotCreateDevice], 1, &Replacement, &Original)) {
            OriginalCreateDevice = reinterpret_cast<FCreateDeviceFn>(Original);
            D3dVtable = Vtable;
        }
    }
    return D3d;
}

//WA resolves Direct3D by name at run time; this is where we step in.
FARPROC WINAPI HookGetProcAddress(HMODULE Module, LPCSTR Name) {
    FARPROC Found = NextGetProcAddress(Module, Name);
    if (!Found || HIWORD(reinterpret_cast<ULONG_PTR>(Name)) == 0) return Found;
    if (strcmp(Name, "Direct3DCreate9") == 0) {
        RealCreate = reinterpret_cast<FCreateFn>(Found);
        return reinterpret_cast<FARPROC>(&HookDirect3DCreate9);
    }
    return Found;
}

//Point one of WA's imports at our function; the previous target is kept so other modules' hooks still run.
bool PatchImport(HMODULE Module, const char* Dll, const char* Function, void* Replacement, void** Previous) {
    BYTE* Base = reinterpret_cast<BYTE*>(Module);
    auto* Dos = reinterpret_cast<IMAGE_DOS_HEADER*>(Base);
    auto* Nt = reinterpret_cast<IMAGE_NT_HEADERS*>(Base + Dos->e_lfanew);
    IMAGE_DATA_DIRECTORY Dir = Nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!Dir.VirtualAddress) return false;
    for (auto* Imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(Base + Dir.VirtualAddress); Imp->Name; ++Imp) {
        if (_stricmp(reinterpret_cast<char*>(Base + Imp->Name), Dll) != 0 || !Imp->OriginalFirstThunk) continue;
        auto* Iat = reinterpret_cast<IMAGE_THUNK_DATA*>(Base + Imp->FirstThunk);
        auto* Names = reinterpret_cast<IMAGE_THUNK_DATA*>(Base + Imp->OriginalFirstThunk);
        for (int I = 0; Iat[I].u1.Function; ++I) {
            if (Names[I].u1.Ordinal & IMAGE_ORDINAL_FLAG) continue;
            auto* ByName = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(Base + Names[I].u1.AddressOfData);
            if (strcmp(reinterpret_cast<char*>(ByName->Name), Function) != 0) continue;
            return PatchSlots(reinterpret_cast<void**>(&Iat[I].u1.Function), 1, &Replacement, Previous);
        }
    }
    return false;
}

void Install() {
    GetModuleFileNameA(SelfModule, LogPath, MAX_PATH);
    if (char* Dot = strrchr(LogPath, '.')) strcpy_s(Dot, LogPath + MAX_PATH - Dot, ".log");
    DeleteFileA(LogPath);
    HMODULE Wa = GetModuleHandleA(nullptr);
    Delta = reinterpret_cast<DWORD>(Wa) - ImageBase;
    DWORD Mode = ReadOption(OptionDebug, 0);
    DebugMode = Mode > MaxMode ? 1 : static_cast<int>(Mode);
    Logf("wkNav loaded, debug overlay mode %d (Ctrl+Shift+N in a match cycles it)", DebugMode.load());
    //The check that this is the WA build these addresses are for: the shape class's test method sits where expected.
    bool bKnown = false;
    __try {
        bKnown = At<DWORD>(ShapeVtable)[4] == 0x57DF70 + Delta;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        bKnown = false;
    }
    if (!bKnown) {
        Logf("this is not the WA 3.8.1 this module knows; nothing was changed");
        return;
    }
    if (!PatchImport(Wa, "KERNEL32.dll", "GetProcAddress", &HookGetProcAddress, reinterpret_cast<void**>(&NextGetProcAddress))
        || !PatchImport(Wa, "USER32.dll", "PeekMessageA", &HookPeekMessageA, reinterpret_cast<void**>(&NextPeekMessageA)))
        Logf("imports not patched; the overlay is unavailable");
}
}

WKNAV_API void __cdecl wkNav_SetDebug(int Mode) {
    DebugMode = Mode < 0 ? 0 : Mode > MaxMode ? MaxMode : Mode;
}

WKNAV_API int __cdecl wkNav_Request(void) {
    bWanted = true;
    return Current && bDataFresh ? 1 : 0;
}

WKNAV_API int __cdecl wkNav_Acquire(FWkNavData* Out) {
    bWanted = true;
    if (!Out || !Current) return 0;
    Out->Handle = new std::shared_ptr<FBuilt>(Current);
    Out->Map = &Current->Map;
    Out->Air = &Current->Air;
    Out->MapSize = static_cast<int>(sizeof(Nav::FMap));
    Out->AirSize = static_cast<int>(sizeof(Nav::FAirMesh));
    Out->JetFuel = LastJet.Fuel;
    Out->JetSpeed = LastJet.MaxSpeed;
    Out->bFresh = bDataFresh ? 1 : 0;
    Out->Obstacles = Current->Stamped.data();
    Out->ObstacleCount = static_cast<int>(Current->Stamped.size());
    return 1;
}

WKNAV_API void __cdecl wkNav_Release(void* Handle) {
    delete static_cast<std::shared_ptr<FBuilt>*>(Handle);
}

WKNAV_API int __cdecl wkNav_PlanFlight(int X, int Y, int ToX, int ToY, int* Points, int Capacity, FWkNavFlight* Out) {
    if (!Current) return -1;
    const Nav::FMap& Map = Current->Map;
    Nav::FAccess Acc = Nav::Access(Map, Current->Air, X, Y, LastJet);
    Nav::FPoint Stand = {ToX, ToY};
    //No platform under the worm: the data is from before it came to stand here.
    if (Acc.Platform < 0) return -1;
    if (ToX < 0) {
        //The costliest landing ground moves do not reach, within three quarters of the fuel; failing that one they do reach, then the same with all the fuel.
        const Nav::FAreaAccess* Pick = nullptr;
        const Nav::FFlight& F = Acc.Flight;
        for (int Round = 0; Round < 4 && !Pick; ++Round) {
            const int Most = Round < 2 ? LastJet.Fuel / 4 * 3 : LastJet.Fuel;
            for (const Nav::FAreaAccess& A : Acc.Air)
                if (A.bDirect && (Round % 2 || !A.bByGround) && A.Area != Acc.Area && (LastJet.Fuel <= 0 || A.Fuel <= Most)) Pick = &A;
        }
        //Nowhere else to go: the costliest landing on another platform of the worm's own area.
        int Furthest = -1;
        for (int P = 0; !Pick && P < static_cast<int>(F.PlatformCost.size()); ++P) {
            if (P == Acc.Platform || F.PlatformCost[P] < 0 || (LastJet.Fuel > 0 && F.Fuel(F.PlatformCost[P]) > LastJet.Fuel)) continue;
            if (Furthest < 0 || F.PlatformCost[P] > F.PlatformCost[Furthest]) Furthest = P;
        }
        if (Pick) {
            Stand = Pick->Land;
        } else if (Furthest >= 0) {
            Stand = F.Landing[Furthest];
        } else {
            //Not even that: the far end of the platform the worm stands on.
            const Nav::FPlatform& Own = Map.Platforms[Acc.Platform];
            const int Inset = Own.Count > 12 ? 6 : 0, Left = Own.X0 + Inset, Right = Own.X0 + Own.Count - 1 - Inset;
            const int To = X - Left > Right - X ? Left : Right;
            if (abs(To - X) < 16) return 0;
            Stand = {To, Map.Ys[Own.Ys + To - Own.X0]};
        }
    } else {
        //The standing position nearest the asked one, within a few pixels.
        int Best = -1;
        for (int Dy = -12; Dy <= 12; ++Dy)
            for (int Dx = -6; Dx <= 6; ++Dx) {
                if (Map.Platform(ToX + Dx, ToY + Dy) < 0) continue;
                int D = Dx * Dx + Dy * Dy;
                if (Best >= 0 && Best <= D) continue;
                Best = D;
                Stand = {ToX + Dx, ToY + Dy};
            }
        if (Best < 0) return 0;
    }
    Nav::FFlightPlan Plan;
    if (!Nav::FlyTo(Map, Current->Air, Acc.Flight, LastJet, Stand, &Plan)) return 0;
    if (LastJet.Fuel > 0 && Plan.Fuel > LastJet.Fuel) return 0;
    int Count = static_cast<int>(Plan.Path.size());
    if (Count > Capacity) return 0;
    for (int I = 0; I < Count; ++I) {
        Points[I * 2] = Plan.Path[I].X;
        Points[I * 2 + 1] = Plan.Path[I].Y;
    }
    if (Out) {
        int Platform = Map.Platform(Stand.X, Stand.Y);
        *Out = {Stand.X, Stand.Y, Plan.Fuel, Plan.Frames, LastJet.Fuel, Acc.Reach.Via[Platform] != -2 ? 1 : 0};
    }
    return Count;
}

WKNAV_API int __cdecl wkNav_GetDebug() {
    return DebugMode;
}

BOOL WINAPI DllMain(HINSTANCE Instance, DWORD Reason, LPVOID) {
    if (Reason == DLL_PROCESS_ATTACH) {
        SelfModule = Instance;
        DisableThreadLibraryCalls(Instance);
        Install();
    }
    return TRUE;
}
