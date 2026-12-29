//The air mesh of air.h and the jet pack queries on it.
#include "air.h"

#include <algorithm>
#include <cstdlib>
#include <queue>

namespace Nav {

namespace {
const int T = FAirMesh::TileSize;
const uint16_t None = 0xFFFF;
const int LandReach = 32; //A landing sinks at most this far from the mesh onto its standing position.
const int TakeoffSide = 16; //A take-off with no clear air straight above looks this far to either side,
const int TakeoffUp = 48;   //and this far up.

//Cut a T x T grid of flags into rectangles: runs along each row, joined with the same run in the row before.
void CutRows(const uint8_t* Clear, std::vector<FAirRect>& Out) {
    struct FRun { int X0, X1, Rect; };
    std::vector<FRun> Above, Here;
    for (int Y = 0; Y < T; ++Y) {
        Here.clear();
        size_t From = 0;
        for (int X = 0; X < T;) {
            if (!Clear[Y * T + X]) {
                ++X;
                continue;
            }
            int End = X;
            while (End + 1 < T && Clear[Y * T + End + 1]) ++End;
            while (From < Above.size() && Above[From].X0 < X) ++From;
            if (From < Above.size() && Above[From].X0 == X && Above[From].X1 == End) {
                Out[Above[From].Rect].Y1 = static_cast<int16_t>(Y);
                Here.push_back(Above[From]);
            } else {
                Here.push_back({X, End, static_cast<int>(Out.size())});
                Out.push_back({static_cast<int16_t>(X), static_cast<int16_t>(Y), static_cast<int16_t>(End), static_cast<int16_t>(Y), 0, 0, 0, 0});
            }
            X = End + 1;
        }
        Above.swap(Here);
    }
}

long long Cross(FPoint A, FPoint B, FPoint C) {
    return static_cast<long long>(B.X - A.X) * (C.Y - A.Y) - static_cast<long long>(B.Y - A.Y) * (C.X - A.X);
}

bool Same(FPoint A, FPoint B) {
    return A.X == B.X && A.Y == B.Y;
}

//The cheapest way through a portal from `From`: straight across, or at one of its ends.
//`Cost` takes the flight to the last position before the border plus the step over it; the position after it is returned.
FPoint Nearest(const FAirPortal& P, FPoint From, int* Cost) {
    const int X0 = P.X0 - P.Dx, Y0 = P.Y0 - P.Dy, X1 = P.X1 - P.Dx, Y1 = P.Y1 - P.Dy;
    FPoint Best = {std::min(std::max(From.X, X0), X1), std::min(std::max(From.Y, Y0), Y1)};
    *Cost = Thrust(From, Best);
    const FPoint Ends[2] = {{X0, Y0}, {X1, Y1}};
    for (FPoint End : Ends) {
        int C = Thrust(From, End);
        if (C < *Cost) {
            *Cost = C;
            Best = End;
        }
    }
    *Cost += P.Dy > 0 ? 0 : 1;
    return {Best.X + P.Dx, Best.Y + P.Dy};
}

//Cost of a flight given in half pixels.
int PathCost(const std::vector<FPoint>& Path) {
    int Cost = 0;
    for (size_t I = 1; I < Path.size(); ++I) Cost += Thrust(Path[I - 1], Path[I]);
    return (Cost + 1) / 2;
}

//Pull the string tight through a row of portals (the funnel method); `Left` and `Right` include both ends of the flight.
std::vector<FPoint> Pull(const std::vector<FPoint>& Left, const std::vector<FPoint>& Right) {
    std::vector<FPoint> Out;
    const int Count = static_cast<int>(Left.size());
    FPoint Apex = Left[0], L = Left[0], R = Right[0];
    int ApexAt = 0, LAt = 0, RAt = 0;
    Out.push_back(Apex);
    for (int I = 1; I < Count; ++I) {
        if (Cross(Apex, R, Right[I]) >= 0) {
            if (Same(Apex, R) || Cross(Apex, L, Right[I]) < 0) {
                R = Right[I];
                RAt = I;
            } else {
                Out.push_back(L);
                Apex = L;
                ApexAt = LAt;
                R = Apex;
                RAt = ApexAt;
                I = ApexAt;
                continue;
            }
        }
        if (Cross(Apex, L, Left[I]) <= 0) {
            if (Same(Apex, L) || Cross(Apex, R, Left[I]) > 0) {
                L = Left[I];
                LAt = I;
            } else {
                Out.push_back(R);
                Apex = R;
                ApexAt = RAt;
                L = Apex;
                LAt = ApexAt;
                I = ApexAt;
                continue;
            }
        }
    }
    if (!Same(Out.back(), Left[Count - 1])) Out.push_back(Left[Count - 1]);
    return Out;
}
}

int Thrust(FPoint From, FPoint To) {
    int Across = abs(To.X - From.X), Up = From.Y - To.Y;
    return std::max(Across, Up);
}

int FAirMesh::LocalAt(int X, int Y) const {
    if (X < 0 || X >= W || Y < -Sky || Y >= H) return -1;
    int Row = Y + Sky, Tile = (Row / T) * Cols + X / T;
    uint16_t Id = Tiles[Tile].Ids[(Row % T) * T + X % T];
    return Id == None ? -1 : Tile * 65536 + Id;
}

int FAirMesh::RectAt(int X, int Y) const {
    int At = LocalAt(X, Y);
    return At < 0 ? -1 : Tiles[At >> 16].First + (At & 0xFFFF);
}

void FAirMesh::Cut(const FMap& Map, int Index) {
    FTile& Tile = Tiles[Index];
    const int Left = (Index % Cols) * T, Top = (Index / Cols) * T - Sky, M = Margin, Side = T + 2 * M;
    //Where the worm fits, for the tile and `Margin` cells around it; off the sides and above the sky counts as open.
    std::vector<uint8_t> Fits(static_cast<size_t>(Side) * Side), Wide(static_cast<size_t>(Side) * T);
    for (int Ly = 0; Ly < Side; ++Ly) {
        int Y = Top + Ly - M;
        for (int Lx = 0; Lx < Side; ++Lx) {
            int X = Left + Lx - M;
            bool bOpen = X < 0 || X >= W || Y < -Sky;
            if (!bOpen && Y < H && Y + Map.Rules.WaterMargin < Map.Rules.WaterY) bOpen = Map.IsFree(X, Y) && !(Map.Cell(X, Y) & ECell::Hazard);
            Fits[static_cast<size_t>(Ly) * Side + Lx] = bOpen;
        }
    }
    for (int Ly = 0; Ly < Side; ++Ly) {
        const uint8_t* Row = &Fits[static_cast<size_t>(Ly) * Side];
        for (int Lx = 0; Lx < T; ++Lx) {
            uint8_t All = 1;
            for (int D = 0; D <= 2 * M && All; ++D) All = Row[Lx + D];
            Wide[static_cast<size_t>(Ly) * T + Lx] = All;
        }
    }
    uint8_t Clear[T * T], Turned[T * T];
    for (int Ly = 0; Ly < T; ++Ly) {
        for (int Lx = 0; Lx < T; ++Lx) {
            uint8_t All = Left + Lx < W && Top + Ly < H;
            for (int D = 0; D <= 2 * M && All; ++D) All = Wide[static_cast<size_t>(Ly + D) * T + Lx];
            Clear[Ly * T + Lx] = All;
            Turned[Lx * T + Ly] = All;
        }
    }
    //Rows or columns, whichever gives fewer rectangles.
    std::vector<FAirRect> ByColumn;
    Tile.Rects.clear();
    CutRows(Clear, Tile.Rects);
    CutRows(Turned, ByColumn);
    if (ByColumn.size() < Tile.Rects.size()) {
        Tile.Rects.swap(ByColumn);
        for (FAirRect& R : Tile.Rects) {
            std::swap(R.X0, R.Y0);
            std::swap(R.X1, R.Y1);
        }
    }
    Tile.Ids.assign(T * T, None);
    for (size_t I = 0; I < Tile.Rects.size(); ++I) {
        FAirRect& R = Tile.Rects[I];
        for (int Ly = R.Y0; Ly <= R.Y1; ++Ly)
            for (int Lx = R.X0; Lx <= R.X1; ++Lx) Tile.Ids[Ly * T + Lx] = static_cast<uint16_t>(I);
        R.X0 = static_cast<int16_t>(R.X0 + Left);
        R.X1 = static_cast<int16_t>(R.X1 + Left);
        R.Y0 = static_cast<int16_t>(R.Y0 + Top);
        R.Y1 = static_cast<int16_t>(R.Y1 + Top);
    }
}

//Portals: walk each rectangle's four borders and group the cells beyond by the rectangle they belong to.
void FAirMesh::Join(int Index) {
    FTile& Tile = Tiles[Index];
    Tile.Portals.clear();
    for (size_t I = 0; I < Tile.Rects.size(); ++I) {
        const FAirRect& R = Tile.Rects[I];
        const int Sides[4][6] = {
            {R.X0, R.Y0 - 1, 1, 0, 0, -1}, {R.X0, R.Y1 + 1, 1, 0, 0, 1}, {R.X0 - 1, R.Y0, 0, 1, -1, 0}, {R.X1 + 1, R.Y0, 0, 1, 1, 0},
        };
        for (const int* S : Sides) {
            int Count = S[2] ? R.X1 - R.X0 + 1 : R.Y1 - R.Y0 + 1, Open = -1;
            for (int K = 0; K < Count; ++K) {
                int X = S[0] + S[2] * K, Y = S[1] + S[3] * K, To = LocalAt(X, Y);
                if (To < 0) {
                    Open = -1;
                    continue;
                }
                if (Open == To) {
                    Tile.Portals.back().X1 = static_cast<int16_t>(X);
                    Tile.Portals.back().Y1 = static_cast<int16_t>(Y);
                    continue;
                }
                Open = To;
                Tile.Portals.push_back({static_cast<int>(I), To, static_cast<int16_t>(X), static_cast<int16_t>(Y), static_cast<int16_t>(X), static_cast<int16_t>(Y),
                                        static_cast<int8_t>(S[4]), static_cast<int8_t>(S[5])});
            }
        }
    }
}

void FAirMesh::Compile() {
    int Count = 0, Links = 0;
    for (FTile& Tile : Tiles) {
        Tile.First = Count;
        Count += static_cast<int>(Tile.Rects.size());
        Links += static_cast<int>(Tile.Portals.size());
    }
    Rects.clear();
    Rects.reserve(Count);
    Portals.clear();
    Portals.reserve(Links);
    for (const FTile& Tile : Tiles) {
        size_t Next = 0;
        for (size_t I = 0; I < Tile.Rects.size(); ++I) {
            FAirRect R = Tile.Rects[I];
            R.Portals = static_cast<int>(Portals.size());
            for (; Next < Tile.Portals.size() && Tile.Portals[Next].From == static_cast<int>(I); ++Next) {
                FAirPortal P = Tile.Portals[Next];
                P.From = Tile.First + static_cast<int>(I);
                P.To = Tiles[P.To >> 16].First + (P.To & 0xFFFF);
                Portals.push_back(P);
            }
            R.PortalCount = static_cast<int>(Portals.size()) - R.Portals;
            R.Entries = R.EntryCount = 0;
            Rects.push_back(R);
        }
    }
    for (const FAirPortal& P : Portals) ++Rects[P.To].EntryCount;
    int At = 0;
    for (FAirRect& R : Rects) {
        R.Entries = At;
        At += R.EntryCount;
        R.EntryCount = 0;
    }
    Entries.assign(Portals.size(), 0);
    for (int I = 0; I < static_cast<int>(Portals.size()); ++I) {
        FAirRect& R = Rects[Portals[I].To];
        Entries[R.Entries + R.EntryCount++] = I;
    }
}

void FAirMesh::Build(const FMap& Map, int MarginIn, int SkyIn) {
    W = Map.W;
    H = Map.H;
    Margin = std::max(0, MarginIn);
    Sky = std::max(0, SkyIn);
    Cols = (W + T - 1) / T;
    Rows = (H + Sky + T - 1) / T;
    Tiles.assign(static_cast<size_t>(Cols) * Rows, FTile());
    for (int I = 0; I < Cols * Rows; ++I) Cut(Map, I);
    for (int I = 0; I < Cols * Rows; ++I) Join(I);
    Compile();
}

int FAirMesh::Update(const FMap& Map, int X0, int Y0, int X1, int Y1) {
    if (Map.W != W || Map.H != H || Tiles.empty()) {
        Build(Map, Margin, Sky);
        return Cols * Rows;
    }
    //A land pixel decides "fits" for the positions whose mask covers it, and "clear" for `Margin` further.
    int ReachX = Margin, Above = Margin, Below = Margin;
    for (const FBodyRow& Row : Map.Body.Rows) {
        ReachX = std::max({ReachX, Margin - Row.Left, Margin + Row.Right});
        Above = std::max(Above, Margin + Row.Dy);
        Below = std::max(Below, Margin - Row.Dy);
    }
    int Tx0 = std::max(0, (X0 - ReachX) / T), Tx1 = std::min(Cols - 1, (X1 + ReachX) / T);
    int Ty0 = std::max(0, (Y0 - Above + Sky) / T), Ty1 = std::min(Rows - 1, (Y1 + Below + Sky) / T);
    if (X0 - ReachX < 0) Tx0 = 0;
    if (Y0 - Above + Sky < 0) Ty0 = 0;
    int CutCount = 0;
    for (int Ty = Ty0; Ty <= Ty1; ++Ty)
        for (int Tx = Tx0; Tx <= Tx1; ++Tx, ++CutCount) Cut(Map, Ty * Cols + Tx);
    //Their neighbours' portals point at rectangles that are gone.
    for (int Ty = std::max(0, Ty0 - 1); Ty <= std::min(Rows - 1, Ty1 + 1); ++Ty)
        for (int Tx = std::max(0, Tx0 - 1); Tx <= std::min(Cols - 1, Tx1 + 1); ++Tx) Join(Ty * Cols + Tx);
    Compile();
    return CutCount;
}

//Frames a flight given in half pixels takes: legs at the cruise speed, pure sinking at the speed cap.
static int PathFrames(const std::vector<FPoint>& Path, const FJetpack& Jet) {
    long long Frames = 0;
    for (size_t I = 1; I < Path.size(); ++I) {
        long long Across = abs(Path[I].X - Path[I - 1].X), Rise = Path[I - 1].Y - Path[I].Y;
        long long Powered = (std::max(Across, Rise) << 15) / std::max(1, Jet.Cruise), Sinking = Rise < 0 ? ((-Rise) << 15) / std::max(1, Jet.MaxSpeed) : 0;
        Frames += std::max(Powered, Sinking) + 1;
    }
    return static_cast<int>(Frames);
}

//A take-off for a worm with land over it or a wall beside it: the nearest clear position through positions the worm fits in, going up and sideways only.
static void SideTakeoff(const FMap& Map, const FAirMesh& Air, int X, int Y, FFlight* Out) {
    if (!Map.IsFree(X, Y)) return;
    const int Wide = TakeoffSide * 2 + 1;
    std::vector<int> Cost(Wide * (TakeoffUp + 1), -1);
    std::vector<FPoint> Open = {{X, Y}};
    Cost[TakeoffSide] = 0;
    const int Steps[3][2] = {{0, -1}, {-1, 0}, {1, 0}};
    for (size_t I = 0; I < Open.size(); ++I) {
        const FPoint At = Open[I];
        const int Spent = Cost[(Y - At.Y) * Wide + At.X - X + TakeoffSide];
        const int Rect = Air.RectAt(At.X, At.Y);
        if (Rect >= 0) {
            Out->StartRect = Rect;
            Out->Takeoff = At;
            Out->StartCost = Spent;
            return;
        }
        for (const int* Step : Steps) {
            const FPoint To = {At.X + Step[0], At.Y + Step[1]};
            if (abs(To.X - X) > TakeoffSide || Y - To.Y > TakeoffUp || To.Y < -Air.Sky) continue;
            int& Seen = Cost[(Y - To.Y) * Wide + To.X - X + TakeoffSide];
            if (Seen >= 0 || !Map.IsFree(To.X, To.Y)) continue;
            Seen = Spent + 1;
            Open.push_back(To);
        }
    }
}

FFlight Fly(const FMap& Map, const FAirMesh& Air, int X, int Y, const FJetpack& Jet, int LimitFrames) {
    FFlight Out;
    Out.Reserve = Jet.Reserve;
    Out.FuelPerPixel = Jet.Cruise > 0 ? static_cast<int>((static_cast<long long>(Jet.Burn) << 16) / Jet.Cruise) : 0;
    if (Jet.Fuel > 0) Out.Limit = Jet.Fuel <= Jet.Reserve || Out.FuelPerPixel <= 0 ? -2 : (Jet.Fuel - Jet.Reserve) / Out.FuelPerPixel;
    Out.Start = {X, Y};
    Out.PortalCost.assign(Air.Portals.size(), -1);
    Out.PortalPoint.assign(Air.Portals.size(), FPoint{0, 0});
    Out.PortalFrom.assign(Air.Portals.size(), -1);
    Out.PlatformCost.assign(Map.Platforms.size(), -1);
    Out.Landing.assign(Map.Platforms.size(), FPoint{0, 0});
    Out.Approach.assign(Map.Platforms.size(), FPoint{0, 0});
    Out.PlatformVia.assign(Map.Platforms.size(), -1);
    Out.PlatformFrames.assign(Map.Platforms.size(), -1);
    if (Out.Limit == -2) return Out;
    //The time limit caps the thrust as well: a pixel of thrust takes at least 1 / Cruise frames.
    int ReachLimit = Out.Limit;
    if (LimitFrames >= 0) {
        long long ByTime = (static_cast<long long>(LimitFrames) * Jet.Cruise) >> 16;
        if (ReachLimit < 0 || ByTime < ReachLimit) ReachLimit = static_cast<int>(ByTime);
    }

    //Take off straight up to the first clear position.
    for (int Up = 0; Y - Up >= -Air.Sky && Map.IsFree(X, Y - Up) && Out.StartRect < 0; ++Up) {
        Out.StartRect = Air.RectAt(X, Y - Up);
        Out.Takeoff = {X, Y - Up};
        Out.StartCost = Up;
    }
    if (Out.StartRect < 0) SideTakeoff(Map, Air, X, Y, &Out);
    if (Out.StartRect < 0) return Out;

    //Cheapest first over the portals.
    //The search may overrate a flight by up to twice, so it runs past the fuel; the string pulled flights below are what is held against the limit.
    const int Stop = ReachLimit < 0 ? -1 : ReachLimit * 2 + 1;
    typedef std::pair<int, int> FEntry;
    std::priority_queue<FEntry, std::vector<FEntry>, std::greater<FEntry>> Open;
    auto Leave = [&](int Rect, FPoint From, int Cost, int Via) {
        const FAirRect& R = Air.Rects[Rect];
        for (int I = R.Portals; I < R.Portals + R.PortalCount; ++I) {
            int Step = 0;
            FPoint At = Nearest(Air.Portals[I], From, &Step);
            int Total = Cost + Step;
            if (Stop >= 0 && Total > Stop) continue;
            if (Out.PortalCost[I] >= 0 && Out.PortalCost[I] <= Total) continue;
            Out.PortalCost[I] = Total;
            Out.PortalPoint[I] = At;
            Out.PortalFrom[I] = Via;
            Open.push({Total, I});
        }
    };
    Leave(Out.StartRect, Out.Takeoff, Out.StartCost, -1);
    while (!Open.empty()) {
        FEntry Top = Open.top();
        Open.pop();
        if (Top.first != Out.PortalCost[Top.second]) continue;
        Leave(Air.Portals[Top.second].To, Out.PortalPoint[Top.second], Top.first, Top.second);
    }

    //Landings: from the clear position above each standing column, the cheapest way into its rectangle.
    for (int Id = 0; Id < static_cast<int>(Map.Platforms.size()); ++Id) {
        const FPlatform& P = Map.Platforms[Id];
        if (P.bWet) continue;
        //A worm that comes down a pixel off the end of a ledge misses it, so a landing stays clear of the ends.
        const int Inset = P.Count > 2 * Jet.LandInset ? std::max(0, Jet.LandInset) : (P.Count - 1) / 2;
        for (int I = Inset; I < P.Count - Inset; ++I) {
            FPoint Stand = {P.X0 + I, Map.Ys[P.Ys + I]}, Above = Stand;
            int Rect = -1;
            for (int Up = 0; Up <= LandReach && Rect < 0 && Map.IsFree(Stand.X, Stand.Y - Up); ++Up) {
                Above.Y = Stand.Y - Up;
                Rect = Air.RectAt(Above.X, Above.Y);
            }
            if (Rect < 0) continue;
            int Best = Rect == Out.StartRect ? Out.StartCost + Thrust(Out.Takeoff, Above) : -1, Via = -1;
            const FAirRect& R = Air.Rects[Rect];
            for (int K = R.Entries; K < R.Entries + R.EntryCount; ++K) {
                int Portal = Air.Entries[K];
                if (Out.PortalCost[Portal] < 0) continue;
                int Cost = Out.PortalCost[Portal] + Thrust(Out.PortalPoint[Portal], Above);
                if (Best >= 0 && Best <= Cost) continue;
                Best = Cost;
                Via = Portal;
            }
            if (Best < 0 || (Out.PlatformCost[Id] >= 0 && Out.PlatformCost[Id] <= Best)) continue;
            Out.PlatformCost[Id] = Best;
            Out.Landing[Id] = Stand;
            Out.Approach[Id] = Above;
            Out.PlatformVia[Id] = Via;
        }
    }
    //The pulled flight is usually cheaper than the search's corner to corner one.
    for (int Id = 0; Id < static_cast<int>(Map.Platforms.size()); ++Id) {
        if (Out.PlatformCost[Id] < 0) continue;
        std::vector<FPoint> Path = FlyPath(Air, Out, Id);
        int Cost = Out.StartCost + PathCost(std::vector<FPoint>(Path.begin() + 1, Path.end() - 1));
        Out.PlatformCost[Id] = std::min(Out.PlatformCost[Id], Cost);
        Out.PlatformFrames[Id] = PathFrames(Path, Jet);
        if ((Out.Limit >= 0 && Out.PlatformCost[Id] > Out.Limit) || (LimitFrames >= 0 && Out.PlatformFrames[Id] > LimitFrames)) Out.PlatformCost[Id] = -1;
    }
    return Out;
}

//The legs of a flight that ends through portal `Via` (-1: inside the take-off's rectangle) at `Approach`, above `Landing`.
static std::vector<FPoint> Legs(const FAirMesh& Air, const FFlight& Flight, int Via, FPoint Approach, FPoint Landing) {
    std::vector<FPoint> Out;
    std::vector<int> Chain;
    for (int At = Via; At >= 0; At = Flight.PortalFrom[At]) Chain.push_back(At);
    std::reverse(Chain.begin(), Chain.end());
    //The search's own flight, and the same row of portals with the string pulled tight; the cheaper is the answer.
    //In half pixels a portal is the border itself, between the middles of its end cells: a leg between two portals of a rectangle then never leaves the rectangle.
    auto Twice = [](FPoint P) { return FPoint{P.X * 2, P.Y * 2}; };
    std::vector<FPoint> Raw, Left, Right;
    Raw.push_back(Twice(Flight.Takeoff));
    Left.push_back(Twice(Flight.Takeoff));
    Right.push_back(Twice(Flight.Takeoff));
    for (int Portal : Chain) {
        const FAirPortal& P = Air.Portals[Portal];
        FPoint At = Flight.PortalPoint[Portal];
        Raw.push_back({(At.X - P.Dx) * 2, (At.Y - P.Dy) * 2});
        Raw.push_back(Twice(At));
        FPoint A = {P.X0 * 2 - P.Dx, P.Y0 * 2 - P.Dy}, B = {P.X1 * 2 - P.Dx, P.Y1 * 2 - P.Dy};
        bool bALeft = static_cast<long long>(P.Dx) * (A.Y - B.Y) - static_cast<long long>(P.Dy) * (A.X - B.X) > 0;
        Left.push_back(bALeft ? A : B);
        Right.push_back(bALeft ? B : A);
    }
    Raw.push_back(Twice(Approach));
    Left.push_back(Twice(Approach));
    Right.push_back(Twice(Approach));
    std::vector<FPoint> Pulled = Pull(Left, Right);
    const std::vector<FPoint>& Best = PathCost(Pulled) <= PathCost(Raw) ? Pulled : Raw;
    Out.push_back(Twice(Flight.Start));
    for (FPoint P : Best)
        if (!Same(Out.back(), P) || Out.size() == 1) Out.push_back(P);
    Out.push_back(Twice(Landing));
    return Out;
}

std::vector<FPoint> FlyPath(const FAirMesh& Air, const FFlight& Flight, int Platform) {
    if (Platform < 0 || Platform >= static_cast<int>(Flight.PlatformCost.size()) || Flight.PlatformCost[Platform] < 0) return std::vector<FPoint>();
    return Legs(Air, Flight, Flight.PlatformVia[Platform], Flight.Approach[Platform], Flight.Landing[Platform]);
}

bool FlyTo(const FMap& Map, const FAirMesh& Air, const FFlight& Flight, const FJetpack& Jet, FPoint Stand, FFlightPlan* Plan) {
    if (Flight.StartRect < 0 || Map.Platform(Stand.X, Stand.Y) < 0) return false;
    FPoint Above = Stand;
    int Rect = -1;
    for (int Up = 0; Up <= LandReach && Rect < 0 && Map.IsFree(Stand.X, Stand.Y - Up); ++Up) {
        Above.Y = Stand.Y - Up;
        Rect = Air.RectAt(Above.X, Above.Y);
    }
    if (Rect < 0) return false;
    int Best = Rect == Flight.StartRect ? Flight.StartCost + Thrust(Flight.Takeoff, Above) : -1, Via = -1;
    const FAirRect& R = Air.Rects[Rect];
    for (int K = R.Entries; K < R.Entries + R.EntryCount; ++K) {
        int Portal = Air.Entries[K];
        if (Flight.PortalCost[Portal] < 0) continue;
        int Cost = Flight.PortalCost[Portal] + Thrust(Flight.PortalPoint[Portal], Above);
        if (Best >= 0 && Best <= Cost) continue;
        Best = Cost;
        Via = Portal;
    }
    if (Best < 0) return false;
    Plan->Path = Legs(Air, Flight, Via, Above, Stand);
    Plan->Cost = std::min(Best, Flight.StartCost + PathCost(std::vector<FPoint>(Plan->Path.begin() + 1, Plan->Path.end() - 1)));
    Plan->Fuel = Flight.Fuel(Plan->Cost);
    Plan->Frames = PathFrames(Plan->Path, Jet);
    return true;
}

bool FlyToAir(const FAirMesh& Air, const FFlight& Flight, const FJetpack& Jet, FPoint Point, FFlightPlan* Plan) {
    int Rect = Flight.StartRect < 0 ? -1 : Air.RectAt(Point.X, Point.Y);
    if (Rect < 0) return false;
    int Best = Rect == Flight.StartRect ? Flight.StartCost + Thrust(Flight.Takeoff, Point) : -1, Via = -1;
    const FAirRect& R = Air.Rects[Rect];
    for (int K = R.Entries; K < R.Entries + R.EntryCount; ++K) {
        int Portal = Air.Entries[K];
        if (Flight.PortalCost[Portal] < 0) continue;
        int Cost = Flight.PortalCost[Portal] + Thrust(Flight.PortalPoint[Portal], Point);
        if (Best >= 0 && Best <= Cost) continue;
        Best = Cost;
        Via = Portal;
    }
    if (Best < 0) return false;
    //Legs ends on a landing: here that is the point itself, once.
    Plan->Path = Legs(Air, Flight, Via, Point, Point);
    Plan->Path.pop_back();
    Plan->Cost = std::min(Best, Flight.StartCost + PathCost(std::vector<FPoint>(Plan->Path.begin() + 1, Plan->Path.end())));
    Plan->Fuel = Flight.Fuel(Plan->Cost);
    Plan->Frames = PathFrames(Plan->Path, Jet);
    return true;
}

//Where a worm rests for a take-off: its own row on its platform, or the ground below it.
static FPoint RestAt(const FMap& Map, int X, int Y, int Platform) {
    int Sx = X, Sy = Y;
    if (Platform < 0) return {Sx, Sy};
    const int Near[] = {0, 1, -1, 2, -2};
    for (int Dy : Near)
        if (Map.Platform(X, Y + Dy) == Platform) return {X, Y + Dy};
    Map.Fall(Sx, Sy);
    return {Sx, Sy};
}

//Flies from a spot, goes on by ground from every landing and lists the areas got to.
//`Wait`: frames already spent before this flight; `Fuel`: what every area is listed with, -1 for the flight's own.
static void FlyOn(const FMap& Map, const FAirMesh& Air, FPoint From, const FJetpack& Jet, int FlightLimit, int Wait, int Fuel, unsigned Drops, const std::vector<int>& Need,
                  FAccess& Out) {
    const int Areas = static_cast<int>(Map.Areas.size()), Platforms = static_cast<int>(Map.Platforms.size());
    Out.Flight = Fly(Map, Air, From.X, From.Y, Jet, FlightLimit);
    std::vector<FStart> Landings;
    std::vector<int> Landed;
    for (int Id = 0; Id < Platforms; ++Id) {
        if (Out.Flight.PlatformCost[Id] < 0) continue;
        Landings.push_back({Id, Out.Flight.Landing[Id].X, Wait + Out.Flight.PlatformFrames[Id]});
        Landed.push_back(Id);
    }
    Out.AirReach = ReachFrom(Map, Landings, MovesWith(Drops), FlightLimit < 0 ? -1 : Wait + FlightLimit);
    //Per area the landing that costs the least fuel, then the least time.
    std::vector<int> Cost(Areas, -1), On(Areas, -1), When(Areas, -1);
    for (int Id = 0; Id < Platforms; ++Id) {
        if (Out.AirReach.Origin[Id] < 0) continue;
        int Start = Landed[Out.AirReach.Origin[Id]], C = Out.Flight.PlatformCost[Start], Area = Map.Platforms[Id].Area, Frames = Out.AirReach.Frames[Id];
        if (Cost[Area] >= 0 && (Cost[Area] < C || (Cost[Area] == C && When[Area] <= Frames))) continue;
        Cost[Area] = C;
        On[Area] = Start;
        When[Area] = Frames;
    }
    for (int Area = 0; Area < Areas; ++Area)
        if (Cost[Area] >= 0)
            Out.Air.push_back({Area, static_cast<uint8_t>(ELinkKind::Walk), Map.Platforms[On[Area]].Area == Area, Need[Area] >= 0, Fuel >= 0 ? Fuel : Out.Flight.Fuel(Cost[Area]),
                               When[Area], On[Area], Out.Flight.Landing[On[Area]]});
    std::stable_sort(Out.Air.begin(), Out.Air.end(), [](const FAreaAccess& A, const FAreaAccess& B) { return A.Fuel < B.Fuel; });
}

int AccessVia(const FMap& Map, const FAirMesh& Air, int X, int Y, const FJetpack& Jet, FPoint Via, double Seconds, int AfterFrames, unsigned Drops, FAccess* Out,
               FFlightPlan* ToVia) {
    *Out = FAccess();
    const int Limit = Map.LimitFrames(Seconds);
    FReach Ground = Reach(Map, X, Y, Seconds, Drops);
    Out->Platform = Ground.Start;
    if (Out->Platform >= 0) Out->Area = Map.Platforms[Out->Platform].Area;
    std::vector<int> Need(Map.Areas.size(), -1);
    for (int Id = 0; Id < static_cast<int>(Map.Platforms.size()); ++Id)
        if (Ground.Via[Id] != -2) Need[Map.Platforms[Id].Area] = 0;
    FPoint Rest = RestAt(Map, X, Y, Out->Platform);
    FFlight There = Fly(Map, Air, Rest.X, Rest.Y, Jet, Limit);
    if (Air.RectAt(Via.X, Via.Y) < 0) return 1;
    if (!FlyToAir(Air, There, Jet, Via, ToVia)) return 2;
    if ((Jet.Fuel > 0 && ToVia->Fuel > Jet.Fuel) || (Limit >= 0 && ToVia->Frames > Limit)) return 2;
    FJetpack Free = Jet;
    Free.Fuel = 0;
    FlyOn(Map, Air, Via, Free, AfterFrames < 0 ? 0 : AfterFrames, ToVia->Frames, ToVia->Fuel, Drops, Need, *Out);
    return 0;
}

FAccess Access(const FMap& Map, const FAirMesh& Air, int X, int Y, const FJetpack& Jet, double Seconds, unsigned Drops) {
    FAccess Out;
    const int Limit = Map.LimitFrames(Seconds);
    Out.Reach = Reach(Map, X, Y, Seconds, Drops);
    Out.Platform = Out.Reach.Start;
    if (Out.Platform >= 0) Out.Area = Map.Platforms[Out.Platform].Area;
    const int Areas = static_cast<int>(Map.Areas.size()), Platforms = static_cast<int>(Map.Platforms.size());

    std::vector<int> Need(Areas, -1), Soonest(Areas, -1);
    for (int Id = 0; Id < Platforms; ++Id) {
        if (Out.Reach.Via[Id] == -2) continue;
        int Area = Map.Platforms[Id].Area;
        if (Need[Area] < 0 || Out.Reach.Need[Id] < Need[Area]) Need[Area] = Out.Reach.Need[Id];
        if (Soonest[Area] < 0 || Out.Reach.Frames[Id] < Soonest[Area]) Soonest[Area] = Out.Reach.Frames[Id];
    }
    for (int Area = 0; Area < Areas; ++Area)
        if (Need[Area] >= 0) Out.Ground.push_back({Area, static_cast<uint8_t>(Need[Area]), true, true, 0, Soonest[Area], Out.Platform, FPoint{X, Y}});

    //Fly from where the worm rests, then go on by ground from every landing with the time that is left.
    FlyOn(Map, Air, RestAt(Map, X, Y, Out.Platform), Jet, Limit, 0, -1, Drops, Need, Out);
    return Out;
}

}
