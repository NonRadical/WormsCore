//Builds the navigation data of nav.h from the land bits.
//The movement rules mirror WA 3.8.1's CPU search (0x567030).
#include "nav.h"

#include <algorithm>
#include <cstdlib>
#include <queue>

namespace Nav {

FBody DefaultBody() {
    FBody Body;
    for (int Dy = -9; Dy <= 6; ++Dy) {
        int Half = Dy <= -6 ? 3 : Dy <= 0 ? 4 : Dy <= 3 ? 3 : 2;
        Body.Rows.push_back({Dy, -Half, Half});
    }
    return Body;
}

namespace {
const int JumpSpread = 3; //Pixels apart a jump may land from different places within its starting pixel.
const int SolidNear = 7, SolidUnder = 12; //A landing this near a stamped worm or drum, across and up or down, rests on it or against it.
const int GroundNear = 4; //A jumping worm with land this near under it is taking off or landing.
const int SunkWithin = 16; //Pixels above a worm its standing position is looked for, for one sunk into the floor.
const int BanWithin = 3; //Pixels a link's start may be from a banned one and still be it.

int Mul16(int A, int B) {
    return static_cast<int>((static_cast<long long>(A) * B) >> 16);
}
}

//True when no land lies in columns Left..Right of row Y; anything outside the map is open.
bool FMap::SpanOpen(int Left, int Right, int Y) const {
    if (Y < -Sky || Y >= H) return true;
    if (Left < 0) Left = 0;
    if (Right >= W) Right = W - 1;
    if (Left > Right) return true;
    return Run[static_cast<size_t>(Y + Sky + Pad) * Pw + Left + Pad] >= Right - Left + 1;
}

bool FMap::IsFree(int X, int Y) const {
    if (X >= 0 && Y >= -Sky && X < W && Y < H) return (Cells[Index(X, Y)] & ECell::Free) != 0;
    for (const FBodyRow& Row : Body.Rows)
        if (!SpanOpen(X + Row.Left, X + Row.Right, Y + Row.Dy)) return false;
    return true;
}

int FMap::Walk(int& X, int& Y, int Dir) const {
    int Nx = X + Dir;
    if (!IsFree(Nx, Y)) {
        for (int I = 1; I <= Rules.Step; ++I) {
            if (IsFree(Nx, Y - I)) {
                X = Nx;
                Y -= I;
                return 1;
            }
        }
        return 0;
    }
    X = Nx;
    for (int I = 0; I < Rules.Step; ++I) {
        if (!IsFree(Nx, Y + I + 1)) {
            Y += I;
            return 1;
        }
    }
    return -1;
}

bool FMap::Fall(int X, int& Y) const {
    int At = Y;
    while (At < H && IsFree(X, At + 1)) ++At;
    if (At >= H) return false;
    Y = At;
    return true;
}

bool FMap::Flat(int X, int Y) const {
    for (int Dir = -1; Dir <= 1; Dir += 2) {
        int Fx = X, Fy = Y;
        for (int I = 0; I < Rules.FlatReach; ++I) {
            if (Walk(Fx, Fy, Dir) != 1) return false;
            if (abs(Fy - Y) > Rules.FlatRise) return false;
        }
    }
    return true;
}

//One frame's move as the game steps it (sweep 0x4FBDC0), from a 16.16 position along a 16.16 speed.
//The longer axis goes a pixel at a time and is tested with the other axis where it was, then the other axis is tested where it has got to.
//0 = moved freely, 1 = stopped by land above or below, 2 = stopped by land to the side; the position is where the worm stopped.
int FMap::Sweep(int& X, int& Y, int Vx, int Vy) const {
    const int Tx = X + Vx, Ty = Y + Vy;
    if ((Tx >> 16) == (X >> 16) && (Ty >> 16) == (Y >> 16)) {
        X = Tx;
        Y = Ty;
        return 0;
    }
    const bool bXMajor = !(abs(Vx) < abs(Vy));
    const int M0 = bXMajor ? X : Y, N0 = bXMajor ? Y : X, Dm = bXMajor ? Vx : Vy, Dn = bXMajor ? Vy : Vx, Tm = bXMajor ? Tx : Ty, Tn = bXMajor ? Ty : Tx;
    auto Blocked = [&](int Major, int Minor) { return bXMajor ? !IsFree(Major >> 16, Minor >> 16) : !IsFree(Minor >> 16, Major >> 16); };
    const int Whole = ~0xFFFF, Step = M0 >= Tm ? -0x10000 : 0x10000;
    int LastM = M0, LastN = N0;
    for (;;) {
        const int Next = abs(Tm - LastM) >= 0x10000 ? ((LastM + Step) & Whole) : Tm;
        if (Blocked(Next, LastN)) {
            (bXMajor ? X : Y) = Step < 0 ? (LastM & Whole) : (LastM | 0xFFFF);
            (bXMajor ? Y : X) = LastN;
            return bXMajor ? 2 : 1;
        }
        LastM = Next;
        const int Done = static_cast<int>((static_cast<long long>(abs(Dm) - abs(Tm - Next)) << 16) / abs(Dm));
        const int Side = N0 + Mul16(Dn, Done);
        if ((Side >> 16) != (LastN >> 16) && Blocked(Next, Side)) {
            (bXMajor ? X : Y) = Next;
            (bXMajor ? Y : X) = Tn < N0 ? (LastN & Whole) : (LastN | 0xFFFF);
            return bXMajor ? 1 : 2;
        }
        LastN = Side;
        if (Next == Tm) break;
    }
    X = Tx;
    Y = Ty;
    return 0;
}

//A jump flown as the game does it from an exact 16.16 position: true when the first land the worm meets is the floor it comes down on.
bool FMap::JumpLands(int X, int Y, int Vx, int Vy, FPoint* Landing, int* Frames) const {
    for (int Frame = 1; Frame < Rules.JumpFrames; ++Frame) {
        Vy += Rules.Gravity;
        const int Side = Sweep(X, Y, Vx, Vy);
        if (Side == 0) continue;
        if (Side != 1 || Vy <= 0 || Vy >= Rules.MaxFallSpeed) return false;
        *Landing = {X >> 16, Y >> 16};
        if (Frames) *Frames = Frame + Rules.JumpWait;
        return true;
    }
    return false;
}

//A worm stands anywhere within its pixel, so a jump must come down in about the same place from each corner of it and from its middle.
bool FMap::JumpSure(int X, int Y, int Vx, int Vy, FPoint* Landing, int* Frames) const {
    if (!JumpLands(X * 0x10000 + 0x8000, Y * 0x10000, Vx, Vy, Landing, Frames)) return false;
    static const int Corners[4][2] = {{0, 0}, {0xFFFF, 0}, {0, 0xFFFF}, {0xFFFF, 0xFFFF}};
    for (const int* Corner : Corners) {
        FPoint Other;
        if (!JumpLands(X * 0x10000 + Corner[0], Y * 0x10000 + Corner[1], Vx, Vy, &Other, nullptr)) return false;
        if (abs(Other.X - Landing->X) > JumpSpread || abs(Other.Y - Landing->Y) > JumpSpread) return false;
    }
    return true;
}

bool FMap::Jump(int X, int Y, int Dir, int Kind, FPoint* Landing, std::vector<FPoint>* Path, int* Frames) const {
    const int Vx = Rules.JumpVx[Kind] * Dir, Vy = Rules.JumpVy[Kind];
    const int XStart = X * 0x10000, YStart = Y * 0x10000;
    int LastY = YStart, Px = X, Py = Y;
    bool bInHazard = (Cell(X, Y) & ECell::Hazard) != 0; //A jump may leave a hazard zone, not enter one.
    //The sampled flight below only sorts out the hopeless ones cheaply; the game's own stepping decides.
    auto Lands = [&](FPoint* Landing, int* Frames) {
        FPoint Land;
        int Taken = 0;
        if (!JumpSure(X, Y, Vx, Vy, &Land, &Taken)) return false;
        for (const FSolidBox& B : Rules.Solids)
            if (Land.X + SolidNear >= B.Left && Land.X - SolidNear <= B.Right && Land.Y + SolidUnder >= B.Top && Land.Y - SolidUnder <= B.Bottom) return false;
        if ((Cell(Land.X, Land.Y) & ECell::Hazard) && !bInHazard) return false;
        if (Landing) *Landing = Land;
        if (Frames) *Frames = Taken;
        return true;
    };
    for (int T = 0x10000; T < Rules.JumpFrames * 0x10000; T += 0x10000) {
        int Fx = XStart + Mul16(Vx, T);
        int Fy = YStart + Mul16(Rules.Gravity, Mul16(T + 0x10000, T)) / 2 + Mul16(Vy, T);
        int Speed = Fy - LastY;
        LastY = Fy;
        int Ix = Fx >> 16, Iy = Fy >> 16;
        //A fast fall goes into the floor between two samples: that is a landing for the exact flight to judge.
        const bool bSunk = (Ix != Px || Iy != Py) && !IsFree(Ix, Iy);
        if (bSunk && Speed < 0x10000) return false;
        if (bSunk) return Speed < Rules.MaxFallSpeed && Lands(Landing, Frames);
        //Clear of the ground, the worm must also fit a little to either side.
        if (Rules.JumpClear > 0 && IsFree(Ix, Iy + GroundNear) && (!IsFree(Ix - Rules.JumpClear, Iy) || !IsFree(Ix + Rules.JumpClear, Iy))) return false;
        const bool bHazard = (Cell(Ix, Iy) & ECell::Hazard) != 0;
        if (bHazard && !bInHazard) return false;
        bInHazard = bHazard;
        Px = Ix;
        Py = Iy;
        if (Path) Path->push_back({Ix, Iy});
        if (Speed < 0x10000) continue;
        if (Speed >= Rules.MaxFallSpeed) return false;
        if (IsFree(Ix, Iy + 2)) continue;
        return Lands(Landing, Frames);
    }
    return false;
}

//The fall is flown as the game steps a worm: free until the hurting speed, then under the parachute.
//Land to the side stops the drift and the worm sinks on along it.
bool FMap::Chute(int X0, int Y0, FPoint* Landing, int* Frames, FPoint* Open, std::vector<FPoint>* Path) const {
    int X = X0 * 0x10000 + 0x8000, Y = Y0 * 0x10000, Vx = 0, Vy = 0;
    bool bOpen = false;
    bool bInHazard = (Cell(X0, Y0) & ECell::Hazard) != 0;
    for (int Frame = 1; Frame < Rules.ChuteFrames; ++Frame) {
        if (bOpen) {
            Vx = Mul16(Vx + Rules.Wind, Rules.ChuteKeep);
            Vy = Mul16(Vy + Rules.Gravity, Rules.ChuteKeep);
        } else {
            Vy += Rules.Gravity;
        }
        const int Side = Sweep(X, Y, Vx, Vy);
        const int Ix = X >> 16, Iy = Y >> 16;
        if (Ix < 0 || Ix >= W || Iy >= H) return false;
        const bool bHazard = (Cell(Ix, Iy) & ECell::Hazard) != 0;
        if (bHazard && !bInHazard) return false;
        bInHazard = bHazard;
        if (Path && bOpen && Frame % 8 == 0) Path->push_back({Ix, Iy});
        if (Side == 2) {
            Vx = 0;
        } else if (Side == 1) {
            if (!bOpen || (Cell(Ix, Iy) & (ECell::Stand | ECell::Avoid)) != ECell::Stand) return false;
            *Landing = {Ix, Iy};
            if (Frames) *Frames = Frame + Rules.ChuteLand;
            return true;
        }
        if (!bOpen && Vy >= Rules.MaxFallSpeed) {
            bOpen = true;
            if (Open) *Open = {Ix, Iy};
            if (Path) Path->push_back({Ix, Iy});
        }
    }
    return false;
}

//A parachute link for every platform end a worm walks off into a fall long enough to open one.
void FMap::AddChuteLinks() {
    for (int Id = 0; Id < static_cast<int>(Platforms.size()); ++Id) {
        const FPlatform& P = Platforms[Id];
        for (int Dir = -1; Dir <= 1; Dir += 2) {
            const int X0 = Dir < 0 ? P.X0 : P.X0 + P.Count - 1, Y0 = PlatformY(P, X0);
            int X1 = X0, Y1 = Y0;
            if (Walk(X1, Y1, Dir) != -1) continue;
            FPoint Land;
            int Frames = 0;
            if (!Chute(X1, Y0, &Land, &Frames)) continue;
            const int To = Platform(Land.X, Land.Y);
            if (To < 0 || To == Id) continue;
            Links.push_back({static_cast<uint8_t>(ELinkKind::Parachute), static_cast<int8_t>(Dir), static_cast<int16_t>(X0), static_cast<int16_t>(Y0), static_cast<int16_t>(Land.X),
                             static_cast<int16_t>(Land.Y), Id, To, WalkTime(1) + Frames});
        }
    }
}

//A ledge for every platform end with no ground to step onto.
void FMap::AddLedges() {
    const int BodyUnder = 8; //A worm this near above the water line is in it.
    Ledges.clear();
    LedgeAt.assign(Platforms.size() * 2, -1);
    for (int Id = 0; Id < static_cast<int>(Platforms.size()); ++Id) {
        const FPlatform& P = Platforms[Id];
        for (int Side = 0; Side < 2; ++Side) {
            const int Dir = Side ? 1 : -1;
            const int X0 = Dir < 0 ? P.X0 : P.X0 + P.Count - 1, Y0 = PlatformY(P, X0);
            int X1 = X0, Y1 = Y0;
            const int Step = Walk(X1, Y1, Dir);
            if (Step == 0) continue;
            //Ground that runs on down to the water is an edge as well: the next step is too near it.
            const bool bShore = Step == 1;
            if (bShore && (P.bWet || !(Cell(X1, Y1) & ECell::Wet))) continue;
            const int Floor = std::min(H, Rules.WaterY);
            while (!bShore && Y1 < Floor && IsFree(X1, Y1 + 1)) ++Y1;
            const bool bWater = bShore || X1 < 0 || X1 >= W || Y1 >= Floor || Y1 + BodyUnder >= Rules.WaterY;
            FLedge L;
            L.X = static_cast<int16_t>(X0);
            L.Y = static_cast<int16_t>(Y0);
            L.LandX = static_cast<int16_t>(X1);
            L.LandY = static_cast<int16_t>(bShore ? Y1 : bWater ? std::min(Floor, Rules.WaterY) : Y1);
            L.Platform = Id;
            L.Dir = static_cast<int8_t>(Dir);
            L.Kind = bWater ? ELedge::Water : Y1 - Y0 <= MaxFall ? ELedge::Drop : ELedge::Fall;
            LedgeAt[Id * 2 + Side] = static_cast<int>(Ledges.size());
            Ledges.push_back(L);
        }
    }
}

bool FMap::NearLedge(int X, int Y, int Dir, int Within, FLedgeNear* Out) const {
    int Id = Platform(X, Y), Walked = 0;
    for (int Hop = 0; Hop < 12 && Id >= 0; ++Hop) {
        const FPlatform& P = Platforms[Id];
        const int End = Dir < 0 ? P.X0 : P.X0 + P.Count - 1;
        Walked += abs(End - X);
        if (Walked > Within) return false;
        const int Found = LedgeAt[Id * 2 + (Dir > 0 ? 1 : 0)];
        if (Found >= 0) {
            if (Ledges[Found].Kind == ELedge::Drop) return false;
            Out->Ledge = Found;
            Out->Distance = Walked;
            Out->Descent = Ledges[Found].Y - Y;
            return true;
        }
        //The ground goes on: the step onto the next platform that way.
        int Next = -1;
        for (int I = P.Links; I < P.Links + P.LinkCount; ++I) {
            const FLink& Link = Links[I];
            if (Link.Kind != ELinkKind::Walk || Link.Dir != Dir) continue;
            Next = Link.To;
            X = Link.X1;
            ++Walked;
            break;
        }
        Id = Next;
    }
    return false;
}

//Sorts the links by platform and tells each platform where its own are; one link is kept per pair of platforms, kind and direction.
void FMap::IndexLinks() {
    auto KeyLess = [](const FLink& A, const FLink& B) {
        if (A.From != B.From) return A.From < B.From;
        if (A.To != B.To) return A.To < B.To;
        if (A.Kind != B.Kind) return A.Kind < B.Kind;
        return A.Dir < B.Dir;
    };
    auto KeySame = [](const FLink& A, const FLink& B) { return A.From == B.From && A.To == B.To && A.Kind == B.Kind && A.Dir == B.Dir; };
    std::stable_sort(Links.begin(), Links.end(), KeyLess);
    Links.erase(std::unique(Links.begin(), Links.end(), KeySame), Links.end());
    for (FPlatform& P : Platforms) P.Links = P.LinkCount = 0;
    for (int I = 0; I < static_cast<int>(Links.size()); ++I) {
        FPlatform& P = Platforms[Links[I].From];
        if (P.LinkCount == 0) P.Links = I;
        ++P.LinkCount;
    }
}

void FMap::SetWind(int Wind) {
    Rules.Wind = Wind;
    Links.erase(std::remove_if(Links.begin(), Links.end(), [](const FLink& Link) { return Link.Kind == ELinkKind::Parachute; }), Links.end());
    AddChuteLinks();
    IndexLinks();
}

int FMap::FallTime(int Pixels) const {
    if (Rules.Gravity <= 0) return 0;
    int Frames = 0;
    for (long long Speed = 0, Distance = 0; Distance < (static_cast<long long>(Pixels) << 16); ++Frames) {
        Speed += Rules.Gravity;
        Distance += Speed;
    }
    return Frames;
}

int FMap::LimitFrames(double Seconds) const {
    if (Seconds < 0) Seconds = Rules.TurnSeconds;
    return Seconds > 0 ? static_cast<int>(Seconds * Rules.Fps) : -1;
}

void FMap::Build(const FGrid& Grid, const FBody& BodyIn, const FRules& RulesIn) {
    W = Grid.W;
    H = Grid.H;
    Body = BodyIn;
    Rules = RulesIn;
    Pad = 1;
    for (const FBodyRow& Row : Body.Rows) Pad = std::max({Pad, abs(Row.Dy) + 1, abs(Row.Left) + 1, abs(Row.Right) + 1});
    Pw = W + 2 * Pad;
    const size_t Count = static_cast<size_t>(W) * (H + Sky);

    //Open run lengths: one lookup then answers "is this span of a body row clear".
    Run.assign(static_cast<size_t>(Pw) * (H + Sky + 2 * Pad), 255);
    for (int Y = -Sky; Y < H; ++Y) {
        uint8_t* Out = &Run[static_cast<size_t>(Y + Sky + Pad) * Pw];
        int Open = 255;
        for (int X = W - 1; X >= 0; --X) {
            Open = Grid.Solid(X, Y) ? 0 : std::min(255, Open + 1);
            Out[X + Pad] = static_cast<uint8_t>(Open);
        }
        for (int X = Pad - 1; X >= 0; --X) {
            Open = std::min(255, Open + 1);
            Out[X] = static_cast<uint8_t>(Open);
        }
    }

    Cells.assign(Count, 0);
    for (int Y = -Sky; Y < H; ++Y) {
        for (int X = 0; X < W; ++X) {
            bool bFits = true;
            for (const FBodyRow& Row : Body.Rows) {
                int Width = Row.Right - Row.Left + 1;
                if (Run[static_cast<size_t>(Y + Row.Dy + Sky + Pad) * Pw + X + Row.Left + Pad] < Width) {
                    bFits = false;
                    break;
                }
            }
            uint8_t Flags = Grid.Solid(X, Y) ? ECell::Solid : 0;
            if (bFits) Flags |= ECell::Free;
            if (Y + Rules.WaterMargin >= Rules.WaterY) Flags |= ECell::Wet;
            Cells[Index(X, Y)] = Flags;
        }
    }
    for (const FHazard& Z : Rules.Hazards)
        for (int Y = std::max(-Sky, Z.Y - Z.Ry); Y <= std::min(H - 1, Z.Y + Z.Ry); ++Y)
            for (int X = std::max(0, Z.X - Z.Rx); X <= std::min(W - 1, Z.X + Z.Rx); ++X)
                if (!Z.bDiamond || abs(X - Z.X) + abs(Y - Z.Y) <= Z.Rx) Cells[Index(X, Y)] |= ECell::Hazard;
    for (int Y = -Sky; Y < H; ++Y)
        for (int X = 0; X < W; ++X)
            if ((Cells[Index(X, Y)] & ECell::Free) && !IsFree(X, Y + 1)) Cells[Index(X, Y)] |= ECell::Stand;

    //The drop after which the next frame would reach the hurting speed.
    MaxFall = 0;
    if (Rules.Gravity > 0) {
        long long Distance = 0;
        for (int Speed = 0; Speed + Rules.Gravity < Rules.MaxFallSpeed; Speed += Rules.Gravity) Distance += Speed;
        MaxFall = static_cast<int>(Distance >> 16);
    }

    //Platforms: chains of standing cells where the step right and the step back left agree.
    //Ground too close to the water gets platforms of its own, so a worm there has somewhere to start from; moves only end on dry ones.
    auto Usable = [&](int X, int Y) { return (Cell(X, Y) & (ECell::Stand | ECell::Avoid)) == ECell::Stand; };
    auto Standing = [&](int X, int Y) { return (Cell(X, Y) & ECell::Stand) != 0; };
    auto Wet = [&](int X, int Y) { return (Cell(X, Y) & ECell::Avoid) != 0; };
    PlatformAt.assign(Count, -1);
    Platforms.clear();
    Ys.clear();
    for (int X = 0; X < W; ++X) {
        for (int Y = -Sky; Y < H; ++Y) {
            if (!Standing(X, Y) || PlatformAt[Index(X, Y)] >= 0) continue;
            int Id = static_cast<int>(Platforms.size());
            FPlatform P = {X, 0, static_cast<int>(Ys.size()), 0, 0};
            P.bWet = Wet(X, Y);
            int Cx = X, Cy = Y;
            for (;;) {
                PlatformAt[Index(Cx, Cy)] = Id;
                Ys.push_back(static_cast<int16_t>(Cy));
                ++P.Count;
                int Nx = Cx, Ny = Cy;
                if (Walk(Nx, Ny, 1) != 1 || !Standing(Nx, Ny) || Wet(Nx, Ny) != P.bWet || PlatformAt[Index(Nx, Ny)] >= 0) break;
                int Bx = Nx, By = Ny;
                if (Walk(Bx, By, -1) != 1 || Bx != Cx || By != Cy) break;
                Cx = Nx;
                Cy = Ny;
            }
            Platforms.push_back(P);
        }
    }

    //Links: stepping or dropping off either end, and the jumps from every column.
    Links.clear();
    auto Add = [&](ELinkKind::Type Kind, int Dir, int X0, int Y0, int X1, int Y1, int From, int Frames) {
        if (!Usable(X1, Y1)) return;
        int To = Platform(X1, Y1);
        if (To < 0 || To == From) return;
        Links.push_back({static_cast<uint8_t>(Kind), static_cast<int8_t>(Dir), static_cast<int16_t>(X0), static_cast<int16_t>(Y0),
                         static_cast<int16_t>(X1), static_cast<int16_t>(Y1), From, To, Frames});
    };
    for (int Id = 0; Id < static_cast<int>(Platforms.size()); ++Id) {
        const FPlatform& P = Platforms[Id];
        for (int Dir = -1; Dir <= 1; Dir += 2) {
            int X0 = Dir < 0 ? P.X0 : P.X0 + P.Count - 1, Y0 = PlatformY(P, X0);
            int X1 = X0, Y1 = Y0;
            int Moved = Walk(X1, Y1, Dir);
            if (Moved == 1) Add(ELinkKind::Walk, Dir, X0, Y0, X1, Y1, Id, WalkTime(1));
            if (Moved == -1 && Fall(X1, Y1)) Add(Y1 - Y0 <= MaxFall ? ELinkKind::Fall : ELinkKind::LethalFall, Dir, X0, Y0, X1, Y1, Id, WalkTime(1) + FallTime(Y1 - Y0));
        }
        for (int I = 0; I < P.Count; ++I) {
            int X0 = P.X0 + I, Y0 = Ys[P.Ys + I];
            if (!Flat(X0, Y0)) continue;
            for (int Kind = 0; Kind < 3; ++Kind) {
                for (int Dir = -1; Dir <= 1; Dir += 2) {
                    FPoint Land;
                    int Frames = 0;
                    if (!Jump(X0, Y0, Dir, Kind, &Land, nullptr, &Frames)) continue;
                    if (!Usable(Land.X, Land.Y) || Platform(Land.X, Land.Y) == Id || !Flat(Land.X, Land.Y)) continue;
                    Add(JumpKinds[Kind], Dir, X0, Y0, Land.X, Land.Y, Id, Frames);
                }
            }
        }
    }
    AddChuteLinks();
    IndexLinks();
    AddLedges();
    BuildEdges();
    BuildAreas();
}

int FMap::EdgeAt(int Id, int X) const {
    const FPlatform& P = Platforms[Id];
    for (int I = P.Edges; I < P.Edges + P.EdgeCount; ++I)
        if (X >= Edges[I].X0 && X <= Edges[I].X1) return I;
    return -1;
}

//Cut each platform's line of standing positions into straight stretches (Douglas-Peucker on whole pixels).
void FMap::BuildEdges() {
    Edges.clear();
    std::vector<FPoint> Spans;
    const long long Limit = static_cast<long long>(EdgeTolerance) * EdgeTolerance;
    for (int Id = 0; Id < static_cast<int>(Platforms.size()); ++Id) {
        FPlatform& P = Platforms[Id];
        const int16_t* Py = &Ys[P.Ys];
        P.Edges = static_cast<int>(Edges.size());
        Spans.clear();
        Spans.push_back({0, P.Count - 1});
        while (!Spans.empty()) {
            FPoint Span = Spans.back();
            Spans.pop_back();
            //The column that strays furthest from the straight line between the span's ends.
            long long Dx = Span.Y - Span.X, Dy = Py[Span.Y] - Py[Span.X], Worst = 0;
            int Split = -1;
            for (int I = Span.X + 1; I < Span.Y; ++I) {
                long long Cross = Dx * (Py[I] - Py[Span.X]) - Dy * (I - Span.X);
                if (Cross * Cross > Worst) {
                    Worst = Cross * Cross;
                    Split = I;
                }
            }
            if (Split >= 0 && Worst > Limit * (Dx * Dx + Dy * Dy)) {
                Spans.push_back({Split, Span.Y});
                Spans.push_back({Span.X, Split});
                continue;
            }
            FEdge Edge = {static_cast<int16_t>(P.X0 + Span.X), Py[Span.X], static_cast<int16_t>(P.X0 + Span.Y), Py[Span.Y], Id, -1, 255, 0};
            int Open = 0;
            for (int I = Span.X; I <= Span.Y; ++I) {
                int X = P.X0 + I, Room = 0;
                while (Room < 255 && Py[I] - Room - 1 >= -Pad && IsFree(X, Py[I] - Room - 1)) ++Room;
                bool bToTop = Py[I] - Room - 1 < -Pad;
                if (bToTop) ++Open;
                else Edge.Headroom = static_cast<uint8_t>(std::min<int>(Edge.Headroom, Room));
            }
            Edge.Sky = static_cast<uint8_t>(Open * 100 / (Span.Y - Span.X + 1));
            Edges.push_back(Edge);
        }
        P.EdgeCount = static_cast<int>(Edges.size()) - P.Edges;
    }
}

//Areas are the strongly connected groups of platforms (Tarjan, without recursion).
void FMap::BuildAreas() {
    const int Count = static_cast<int>(Platforms.size());
    Areas.clear();
    std::vector<int> Index(Count, -1), Low(Count, 0), Next(Count, 0), Stack, Path;
    std::vector<uint8_t> OnStack(Count, 0);
    int Counter = 0;
    for (FPlatform& P : Platforms) P.Area = -1;
    for (int Root = 0; Root < Count; ++Root) {
        if (Index[Root] >= 0) continue;
        Path.push_back(Root);
        while (!Path.empty()) {
            int V = Path.back();
            if (Index[V] < 0) {
                Index[V] = Low[V] = Counter++;
                Next[V] = Platforms[V].Links;
                Stack.push_back(V);
                OnStack[V] = 1;
            }
            const FPlatform& P = Platforms[V];
            if (Next[V] < P.Links + P.LinkCount) {
                //Areas are what a worm moves between unhurt.
                const FLink& Link = Links[Next[V]++];
                if (Link.Kind == ELinkKind::LethalFall || Link.Kind == ELinkKind::Parachute) continue;
                int To = Link.To;
                if (Index[To] < 0) Path.push_back(To);
                else if (OnStack[To]) Low[V] = std::min(Low[V], Index[To]);
                continue;
            }
            Path.pop_back();
            if (!Path.empty()) Low[Path.back()] = std::min(Low[Path.back()], Low[V]);
            if (Low[V] != Index[V]) continue;
            int Id = static_cast<int>(Areas.size());
            FArea Area = {0, 0, 0, 0, 0, 0, 0x7FFF, 0x7FFF, -0x7FFF, -0x7FFF};
            for (;;) {
                int Member = Stack.back();
                Stack.pop_back();
                OnStack[Member] = 0;
                Platforms[Member].Area = Id;
                if (Member == V) break;
            }
            Areas.push_back(Area);
        }
    }
    for (const FPlatform& P : Platforms) {
        FArea& Area = Areas[P.Area];
        ++Area.Platforms;
        Area.Edges += P.EdgeCount;
        Area.Length += P.Count;
        Area.Left = std::min<int16_t>(Area.Left, static_cast<int16_t>(P.X0));
        Area.Right = std::max<int16_t>(Area.Right, static_cast<int16_t>(P.X0 + P.Count - 1));
        for (int I = 0; I < P.Count; ++I) {
            Area.Top = std::min(Area.Top, Ys[P.Ys + I]);
            Area.Bottom = std::max(Area.Bottom, Ys[P.Ys + I]);
        }
    }
    for (FEdge& Edge : Edges) Edge.Area = Platforms[Edge.Platform].Area;
    std::vector<std::vector<int>> Out(Areas.size());
    for (const FLink& Link : Links) {
        int From = Platforms[Link.From].Area, To = Platforms[Link.To].Area;
        if (From == To || Link.Kind == ELinkKind::LethalFall || Link.Kind == ELinkKind::Parachute) continue;
        ++Areas[From].Exits;
        ++Areas[To].Entries;
        Out[From].push_back(To);
    }
    //How much standing ground each area leads to.
    std::vector<int> Seen(Areas.size(), -1), Todo;
    for (int Id = 0; Id < static_cast<int>(Areas.size()); ++Id) {
        Todo.assign(1, Id);
        Seen[Id] = Id;
        while (!Todo.empty()) {
            int At = Todo.back();
            Todo.pop_back();
            Areas[Id].Reach += Areas[At].Length;
            for (int To : Out[At]) {
                if (Seen[To] == Id) continue;
                Seen[To] = Id;
                Todo.push_back(To);
            }
        }
    }
}

int FReach::FramesAt(const FMap& Map, int Platform, int X) const {
    int Best = -1;
    for (int I = First[Platform]; I < First[Platform + 1]; ++I) {
        int When = Arrivals[I].Frames + Map.WalkTime(X - Arrivals[I].X);
        if (Best < 0 || When < Best) Best = When;
    }
    return Limit >= 0 && Best > Limit ? -1 : Best;
}

//Earliest arrivals first.
//A platform keeps every arrival that walking over from an earlier one does not beat.
FReach ReachFrom(const FMap& Map, const std::vector<FStart>& Starts, unsigned Kinds, int Limit, const FBans* Bans) {
    const int Count = static_cast<int>(Map.Platforms.size());
    FReach Out;
    Out.Limit = Limit;
    Out.Via.assign(Count, -2);
    Out.Need.assign(Count, ELinkKind::Walk);
    Out.Frames.assign(Count, -1);
    Out.Origin.assign(Count, -1);
    std::vector<std::vector<FArrival>> Kept(Count);
    struct FLater {
        bool operator()(const FArrival& A, const FArrival& B) const { return A.Frames > B.Frames; }
    };
    std::priority_queue<FArrival, std::vector<FArrival>, FLater> Open;
    for (int I = 0; I < static_cast<int>(Starts.size()); ++I)
        if (Starts[I].Platform >= 0 && (Limit < 0 || Starts[I].Frames <= Limit)) Open.push({Starts[I].Platform, Starts[I].X, Starts[I].Frames, -1, I});
    while (!Open.empty()) {
        FArrival At = Open.top();
        Open.pop();
        bool bBeaten = false;
        for (const FArrival& Other : Kept[At.Platform])
            if (Other.Frames + Map.WalkTime(At.X - Other.X) <= At.Frames) bBeaten = true;
        if (bBeaten) continue;
        if (Kept[At.Platform].empty()) {
            Out.Via[At.Platform] = At.Via;
            Out.Frames[At.Platform] = At.Frames;
            Out.Origin[At.Platform] = At.Origin;
            ++Out.Reached;
        }
        Kept[At.Platform].push_back(At);
        const FPlatform& P = Map.Platforms[At.Platform];
        for (int I = P.Links; I < P.Links + P.LinkCount; ++I) {
            const FLink& Link = Map.Links[I];
            if (!((Kinds >> Link.Kind) & 1)) continue;
            bool bBanned = false;
            if (Bans)
                for (const FBan& Ban : *Bans) bBanned = bBanned || (Ban.Kind == Link.Kind && abs(Ban.X - Link.X0) <= BanWithin && abs(Ban.Y - Link.Y0) <= BanWithin);
            if (bBanned) continue;
            int When = At.Frames + Map.WalkTime(Link.X0 - At.X) + Link.Frames;
            if (Limit >= 0 && When > Limit) continue;
            Open.push({Link.To, Link.X1, When, I, At.Origin});
        }
    }
    Out.First.assign(Count + 1, 0);
    for (int Id = 0; Id < Count; ++Id) {
        Out.First[Id] = static_cast<int>(Out.Arrivals.size());
        Out.Arrivals.insert(Out.Arrivals.end(), Kept[Id].begin(), Kept[Id].end());
    }
    Out.First[Count] = static_cast<int>(Out.Arrivals.size());
    return Out;
}

FReach Reach(const FMap& Map, int X, int Y, double Seconds, unsigned Drops, const FBans* Bans) {
    //A worm at rest can sit a pixel or two off the standing cell, so look just around its position.
    int Start = -1;
    const int Near[] = {0, 1, -1, 2, -2};
    for (int Dy : Near)
        if (Start < 0) Start = Map.Platform(X, Y + Dy);
    for (int Dy = 3; Dy <= 12 && Start < 0 && Map.IsFree(X, Y + Dy); ++Dy) Start = Map.Platform(X, Y + Dy);
    //A worm that has just dug with the blow torch sits lower than any standing position: it walks up out of the floor it sank into.
    for (int Dy = 3; Dy <= SunkWithin && Start < 0; ++Dy) Start = Map.Platform(X, Y - Dy);
    const int Limit = Map.LimitFrames(Seconds);
    std::vector<FStart> Starts;
    if (Start >= 0) Starts.push_back({Start, X, 0});
    //With every kind of move for the times; then again with less, to learn the hardest move each platform needs.
    const unsigned All = MovesWith(Drops);
    FReach Out = ReachFrom(Map, Starts, All, Limit, Bans);
    Out.Start = Start;
    const unsigned Easier[5] = {All, MovesWith(Drops & EDrops::Parachute), SafeMoves, 1u << ELinkKind::Walk | 1u << ELinkKind::Fall, 1u << ELinkKind::Walk};
    const ELinkKind::Type Needs[5] = {ELinkKind::LethalFall, ELinkKind::Parachute, ELinkKind::Jump, ELinkKind::Fall, ELinkKind::Walk};
    int First = 0;
    while (First < 2 && Easier[First + 1] == All) ++First;
    for (size_t Id = 0; Id < Out.Need.size(); ++Id) Out.Need[Id] = Needs[First];
    for (int Pass = First + 1; Pass < 5; ++Pass) {
        if (Pass + 1 < 5 && Easier[Pass] == Easier[Pass + 1]) continue;
        FReach Less = ReachFrom(Map, Starts, Easier[Pass], Limit, Bans);
        for (size_t Id = 0; Id < Out.Need.size(); ++Id) {
            if (Less.Via[Id] == -2) continue;
            Out.Need[Id] = Needs[Pass];
            Out.Via[Id] = Less.Via[Id];
        }
    }
    return Out;
}

}
