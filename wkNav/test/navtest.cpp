//Offline check of nav.cpp: navtest <grid dump> <out.bmp> builds the data from a dumped land grid and writes its picture.
//Dump format (navigation/dumpgrid.py): int32 w, h, stride, bpp, water, then stride*h bytes.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <deque>
#include <vector>

#include "../src/air.h"
#include "../src/sight.h"
#include "../src/nav.h"
#include "../src/paint.h"

//"The worm fits here with the margin", worked out the plain way for every cell of the mesh's rows.
static void ReferenceClear(const Nav::FMap& Map, const Nav::FAirMesh& Air, std::vector<uint8_t>& Clear) {
    const int W = Map.W, Sky = Air.Sky, M = Air.Margin;
    Clear.assign(static_cast<size_t>(W) * (Map.H + Sky), 0);
    auto Fits = [&](int X, int Y) {
        if (X < 0 || X >= W || Y < -Sky) return true;
        return Y < Map.H && Y + Map.Rules.WaterMargin < Map.Rules.WaterY && Map.IsFree(X, Y);
    };
    for (int Y = -Sky; Y < Map.H; ++Y)
        for (int X = 0; X < W; ++X) {
            bool bAll = true;
            for (int Dy = -M; Dy <= M && bAll; ++Dy)
                for (int Dx = -M; Dx <= M && bAll; ++Dx) bAll = Fits(X + Dx, Y + Dy);
            Clear[static_cast<size_t>(Y + Sky) * W + X] = bAll;
        }
}

static int CheckMesh(const Nav::FAirMesh& Air, const std::vector<uint8_t>& Clear) {
    int Bad = 0;
    std::vector<int> Owner(Clear.size(), -1);
    for (int I = 0; I < static_cast<int>(Air.Rects.size()); ++I) {
        const Nav::FAirRect& R = Air.Rects[I];
        for (int Y = R.Y0; Y <= R.Y1; ++Y)
            for (int X = R.X0; X <= R.X1; ++X) {
                int& O = Owner[static_cast<size_t>(Y + Air.Sky) * Air.W + X];
                if (O >= 0 || Air.RectAt(X, Y) != I) ++Bad;
                O = I;
            }
    }
    for (size_t I = 0; I < Clear.size(); ++I)
        if ((Owner[I] >= 0) != (Clear[I] != 0)) ++Bad;
    for (int I = 0; I < static_cast<int>(Air.Portals.size()); ++I) {
        const Nav::FAirPortal& P = Air.Portals[I];
        if (P.From == P.To || (P.X0 != P.X1 && P.Y0 != P.Y1)) ++Bad;
        for (int Y = P.Y0; Y <= P.Y1; ++Y)
            for (int X = P.X0; X <= P.X1; ++X)
                if (Air.RectAt(X, Y) != P.To || Air.RectAt(X - P.Dx, Y - P.Dy) != P.From) ++Bad;
        bool bTwin = false;
        const Nav::FAirRect& Back = Air.Rects[P.To];
        for (int K = Back.Portals; K < Back.Portals + Back.PortalCount; ++K) bTwin = bTwin || Air.Portals[K].To == P.From;
        if (!bTwin) ++Bad;
    }
    return Bad;
}

//The exact cost of the same flight rules, flooded cell by cell: per platform, -1 not reached.
static std::vector<int> ReferenceFlood(const Nav::FMap& Map, const Nav::FAirMesh& Air, const std::vector<uint8_t>& Clear, int Sx, int Sy) {
    const int W = Map.W, Sky = Air.Sky;
    std::vector<int> Cost(Clear.size(), -1), Result(Map.Platforms.size(), -1);
    std::vector<uint8_t> Done(Clear.size(), 0);
    std::deque<int> Open;
    auto Offer = [&](int X, int Y, int C, bool bFront) {
        if (X < 0 || X >= W || Y < -Sky || Y >= Map.H) return;
        size_t At = static_cast<size_t>(Y + Sky) * W + X;
        if (!Clear[At] || (Cost[At] >= 0 && Cost[At] <= C)) return;
        Cost[At] = C;
        if (bFront) Open.push_front(static_cast<int>(At));
        else Open.push_back(static_cast<int>(At));
    };
    for (int Up = 0; Sy - Up >= -Sky && Map.IsFree(Sx, Sy - Up); ++Up)
        if (Air.RectAt(Sx, Sy - Up) >= 0) {
            Offer(Sx, Sy - Up, Up, false);
            break;
        }
    while (!Open.empty()) {
        int At = Open.front();
        Open.pop_front();
        if (Done[At]) continue;
        Done[At] = 1;
        int X = At % W, Y = At / W - Sky, C = Cost[At];
        Offer(X, Y + 1, C, true);
        Offer(X - 1, Y + 1, C + 1, false);
        Offer(X + 1, Y + 1, C + 1, false);
        for (int Dx = -1; Dx <= 1; ++Dx) Offer(X + Dx, Y - 1, C + 1, false);
        Offer(X - 1, Y, C + 1, false);
        Offer(X + 1, Y, C + 1, false);
    }
    for (int Id = 0; Id < static_cast<int>(Map.Platforms.size()); ++Id) {
        const Nav::FPlatform& P = Map.Platforms[Id];
        for (int I = 0; I < P.Count; ++I) {
            int X = P.X0 + I, Y = Map.Ys[P.Ys + I];
            for (int Up = 0; Up <= 32 && Map.IsFree(X, Y - Up); ++Up) {
                int C = Y - Up >= -Sky ? Cost[static_cast<size_t>(Y - Up + Sky) * W + X] : -1;
                if (!Clear[static_cast<size_t>(Y - Up + Sky) * W + X]) continue;
                if (C >= 0 && (Result[Id] < 0 || C < Result[Id])) Result[Id] = C;
                break;
            }
        }
    }
    return Result;
}

int main(int Argc, char** Argv) {
    if (Argc < 3) return 1;
    FILE* F = nullptr;
    if (fopen_s(&F, Argv[1], "rb") != 0 || !F) return 2;
    int Header[5];
    fread(Header, 4, 5, F);
    std::vector<uint8_t> Bits(static_cast<size_t>(Header[2]) * Header[1]);
    fread(Bits.data(), 1, Bits.size(), F);
    fclose(F);
    Nav::FGrid Grid;
    Grid.Bits = Bits.data();
    Grid.W = Header[0];
    Grid.H = Header[1];
    Grid.Stride = Header[2];
    Grid.Bpp = Header[3];
    Nav::FRules Rules;
    Rules.WaterY = Header[4];
    Nav::FMap Map;
    auto Start = std::chrono::steady_clock::now();
    Map.Build(Grid, Nav::DefaultBody(), Rules);
    double Ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Start).count();

    int Columns = 0, Closed = 0;
    for (const Nav::FPlatform& P : Map.Platforms) Columns += P.Count;
    for (const Nav::FArea& A : Map.Areas) Closed += A.Closed();
    printf("%dx%d built in %.1f ms: %d standing columns, %d platforms, %d edges, %d areas (%d closed), %d links\n", Map.W, Map.H, Ms, Columns,
           static_cast<int>(Map.Platforms.size()), static_cast<int>(Map.Edges.size()), static_cast<int>(Map.Areas.size()), Closed, static_cast<int>(Map.Links.size()));

    //NAVTEST_LINKS=x,y lists the links that start within 3 px of a spot.
    if (const char* Spot = getenv("NAVTEST_LINKS")) {
        int Sx = 0, Sy = 0;
        sscanf_s(Spot, "%d,%d", &Sx, &Sy);
        for (const Nav::FLink& L : Map.Links)
            if (abs(L.X0 - Sx) <= 3 && abs(L.Y0 - Sy) <= 3) printf("link kind %d dir %d: %d,%d -> %d,%d\n", static_cast<int>(L.Kind), L.Dir, L.X0, L.Y0, L.X1, L.Y1);
    }

    //NAVTEST_JUMPS=x,y says for each jump from the platform by a spot what became of it.
    if (const char* Spot = getenv("NAVTEST_JUMPS")) {
        int Sx = 0, Sy = 0;
        sscanf_s(Spot, "%d,%d", &Sx, &Sy);
        int Id = -1;
        for (int Dy = 0; Dy <= 24 && Id < 0; ++Dy)
            for (int Sign = -1; Sign <= 1 && Id < 0; Sign += 2) Id = Map.Platform(Sx, Sy + Sign * Dy);
        if (Id < 0) printf("no platform by %d,%d\n", Sx, Sy);
        for (int I = 0; Id >= 0 && I < Map.Platforms[Id].Count; ++I) {
            const Nav::FPlatform& P = Map.Platforms[Id];
            int X0 = P.X0 + I, Y0 = Map.PlatformY(P, X0);
            for (int Kind = 0; Kind < 3; ++Kind) {
                for (int Dir = -1; Dir <= 1; Dir += 2) {
                    const int Vx = Map.Rules.JumpVx[Kind] * Dir, Vy = Map.Rules.JumpVy[Kind];
                    Nav::FPoint Land = {0, 0}, Mid = {0, 0};
                    std::vector<Nav::FPoint> Path;
                    bool bJump = Map.Jump(X0, Y0, Dir, Kind, &Land, &Path);
                    bool bMid = Map.JumpLands(X0 * 0x10000 + 0x8000, Y0 * 0x10000, Vx, Vy, &Mid, nullptr);
                    bool bSure = Map.JumpSure(X0, Y0, Vx, Vy, &Land, nullptr);
                    Nav::FPoint End = Path.empty() ? Nav::FPoint{X0, Y0} : Path.back();
                    printf("jump from %d,%d kind %d dir %2d: flat %d, link test %d, sampled flight %d points to %d,%d, exact flight %d at %d,%d, sure %d", X0, Y0, Kind, Dir,
                           Map.Flat(X0, Y0), bJump, static_cast<int>(Path.size()), End.X, End.Y, bMid, Mid.X, Mid.Y, bSure);
                    if (bMid) printf(", landing: platform %d, cell %x, flat %d", Map.Platform(Mid.X, Mid.Y), Map.Cell(Mid.X, Mid.Y), Map.Flat(Mid.X, Mid.Y));
                    printf("\n");
                }
            }
        }
    }

    //Edges must cover their platform end to end and stay within the tolerance of the standing positions.
    int Bad = 0;
    double Worst = 0;
    for (int Id = 0; Id < static_cast<int>(Map.Platforms.size()); ++Id) {
        const Nav::FPlatform& P = Map.Platforms[Id];
        if (P.EdgeCount < 1 || Map.Edges[P.Edges].X0 != P.X0 || Map.Edges[P.Edges + P.EdgeCount - 1].X1 != P.X0 + P.Count - 1) ++Bad;
        for (int I = P.Edges; I < P.Edges + P.EdgeCount; ++I) {
            const Nav::FEdge& E = Map.Edges[I];
            if (I > P.Edges && (E.X0 != Map.Edges[I - 1].X1 || E.Y0 != Map.Edges[I - 1].Y1)) ++Bad;
            if (E.Y0 != Map.PlatformY(P, E.X0) || E.Y1 != Map.PlatformY(P, E.X1) || E.Area != P.Area) ++Bad;
            for (int X = E.X0; X <= E.X1; ++X) {
                if (Map.EdgeAt(Id, X) < 0) ++Bad;
                double Dx = E.X1 - E.X0, Dy = E.Y1 - E.Y0, Len = sqrt(Dx * Dx + Dy * Dy);
                double D = Len > 0 ? fabs(Dx * (Map.PlatformY(P, X) - E.Y0) - Dy * (X - E.X0)) / Len : 0;
                if (D > Worst) Worst = D;
            }
        }
    }
    //Areas: a link inside an area must have a way back; exits and entries must add up.
    int Exits = 0, Entries = 0, Total = 0;
    for (const Nav::FArea& A : Map.Areas) {
        Exits += A.Exits;
        Entries += A.Entries;
        Total += A.Length;
        if (A.Reach < A.Length || A.Reach > Columns || (A.Closed() && A.Reach != A.Length)) ++Bad;
    }
    if (Exits != Entries || Total != Columns) ++Bad;
    for (int Id = 0; Id < static_cast<int>(Map.Platforms.size()); ++Id) {
        Nav::FReach R = Nav::Reach(Map, Map.Platforms[Id].X0, Map.PlatformY(Map.Platforms[Id], Map.Platforms[Id].X0), 0);
        int Got = 0;
        for (int Other = 0; Other < static_cast<int>(Map.Platforms.size()); ++Other) {
            if (R.Via[Other] == -2) continue;
            Got += Map.Platforms[Other].Count;
            //Same area exactly when each reaches the other.
            Nav::FReach Back = Nav::Reach(Map, Map.Platforms[Other].X0, Map.PlatformY(Map.Platforms[Other], Map.Platforms[Other].X0), 0);
            bool bMutual = Back.Via[Id] != -2;
            if (bMutual != (Map.Platforms[Other].Area == Map.Platforms[Id].Area)) ++Bad;
        }
        if (Got != Map.Areas[Map.Platforms[Id].Area].Reach) ++Bad;
    }
    printf("ground checks: %d problems; an edge strays at most %.2f px (tolerance %d)\n", Bad, Worst, Map.EdgeTolerance);
    for (int I = 0; I < static_cast<int>(Map.Areas.size()); ++I) {
        const Nav::FArea& A = Map.Areas[I];
        if (Argc >= 7 && (A.Length >= 40 || A.Closed()))
            printf("  area %d: %d px in %d platforms, %d edges, exits %d, entries %d, reaches %d px%s, box %d,%d-%d,%d\n", I, A.Length, A.Platforms, A.Edges, A.Exits,
                   A.Entries, A.Reach, A.Closed() ? ", CLOSED" : "", A.Left, A.Top, A.Right, A.Bottom);
    }

    //The air mesh: every clear position in exactly one rectangle, every portal a real shared border with its twin.
    Nav::FAirMesh Air;
    Start = std::chrono::steady_clock::now();
    Air.Build(Map);
    double AirMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Start).count();
    std::vector<uint8_t> Clear;
    ReferenceClear(Map, Air, Clear);
    { int M = CheckMesh(Air, Clear); if (M) printf("mesh problems: %d\n", M); Bad += M; }
    printf("air mesh in %.1f ms: %d rectangles, %d portals in %d tiles of %d px\n", AirMs, static_cast<int>(Air.Rects.size()), static_cast<int>(Air.Portals.size()),
           Air.Cols * Air.Rows, Nav::FAirMesh::TileSize);

    //The access query from the longest platform (or from "x y" given on the command line), with a stock jet pack.
    int Sx = 0, Sy = 0, Longest = -1;
    for (int Id = 0; Id < static_cast<int>(Map.Platforms.size()); ++Id)
        if (Longest < 0 || Map.Platforms[Id].Count > Map.Platforms[Longest].Count) Longest = Id;
    if (Longest >= 0) {
        Sx = Map.Platforms[Longest].X0 + Map.Platforms[Longest].Count / 2;
        Sy = Map.PlatformY(Map.Platforms[Longest], Sx);
    }
    if (Argc >= 5) {
        Sx = atoi(Argv[3]);
        Sy = atoi(Argv[4]);
    }
    Nav::FJetpack Jet;
    if (Argc >= 6) Jet.Fuel = atoi(Argv[5]) << 16;
    Nav::FAccess Acc;
    double BestMs = 1e9;
    for (int Run = 0; Run < 5; ++Run) {
        Start = std::chrono::steady_clock::now();
        Acc = Nav::Access(Map, Air, Sx, Sy, Jet, 0);
        BestMs = std::min(BestMs, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Start).count());
    }
    const Nav::FFlight& Fl = Acc.Flight;
    //Against a pixel by pixel flood of the same rules: the mesh must not find a flight cheaper than is possible, and every leg of a flight must stay in clear air.
    std::vector<int> Exact = ReferenceFlood(Map, Air, Clear, Fl.Start.X, Fl.Start.Y);
    int Reached = 0, Missed = 0, Legs = 0, Blocked = 0, Cheaper = 0;
    double WorstRatio = 1, SumRatio = 0;
    for (int Id = 0; Id < static_cast<int>(Map.Platforms.size()); ++Id) {
        int C = Fl.PlatformCost[Id], E = Exact[Id];
        if (Fl.Limit >= 0 && E > Fl.Limit) E = -1;
        if (C < 0) {
            if (E >= 0) ++Missed;
            continue;
        }
        ++Reached;
        if (Map.Platform(Fl.Landing[Id].X, Fl.Landing[Id].Y) != Id) ++Bad;
        if (Exact[Id] < 0 || C < Exact[Id]) ++Cheaper;
        double Ratio = Exact[Id] > 0 ? static_cast<double>(C) / Exact[Id] : 1;
        WorstRatio = std::max(WorstRatio, Ratio);
        SumRatio += Ratio;
        std::vector<Nav::FPoint> Path = Nav::FlyPath(Air, Fl, Id);
        if (Path.size() < 3) { ++Bad; printf("short path to platform %d: %d points\n", Id, (int)Path.size()); }
        for (size_t K = 2; K + 1 < Path.size(); ++K) {
            ++Legs;
            Nav::FPoint A = Path[K - 1], B = Path[K];
            //Legs are in half pixels; a sample on a border between cells may belong to either.
            int Steps = std::max(abs(B.X - A.X), abs(B.Y - A.Y)) * 2 + 1;
            for (int T = 0; T <= Steps; ++T) {
                double X = (A.X + (B.X - A.X) * static_cast<double>(T) / Steps) / 2, Y = (A.Y + (B.Y - A.Y) * static_cast<double>(T) / Steps) / 2;
                bool bOk = false;
                for (double Ex = -0.01; Ex <= 0.011 && !bOk; Ex += 0.02)
                    for (double Ey = -0.01; Ey <= 0.011 && !bOk; Ey += 0.02) bOk = Air.RectAt(static_cast<int>(floor(X + Ex + 0.5)), static_cast<int>(floor(Y + Ey + 0.5))) >= 0;
                if (!bOk) {
                    ++Blocked;
                    break;
                }
            }
        }
    }
    Bad += Blocked + Cheaper;
    std::vector<int> Seen(Map.Areas.size(), 0);
    int Direct = 0, OnlyAir = 0, AirPx = 0, GroundPx = 0, Last = 0;
    for (const Nav::FAreaAccess& A : Acc.Ground) {
        GroundPx += Map.Areas[A.Area].Length;
        Seen[A.Area] |= 1;
    }
    for (const Nav::FAreaAccess& A : Acc.Air) {
        AirPx += Map.Areas[A.Area].Length;
        Direct += A.bDirect;
        OnlyAir += !A.bByGround;
        if (A.Fuel < Last || A.Fuel < Jet.Reserve || (Jet.Fuel > 0 && A.Fuel > Jet.Fuel)) printf("area %d fuel %d out of order or range\n", A.Area, A.Fuel);
        if (A.bByGround != ((Seen[A.Area] & 1) != 0) || (Seen[A.Area] & 2)) printf("area %d flags\n", A.Area);
        if (A.Fuel < Last || A.Fuel < Jet.Reserve || (Jet.Fuel > 0 && A.Fuel > Jet.Fuel) || A.bByGround != ((Seen[A.Area] & 1) != 0) || (Seen[A.Area] & 2)) ++Bad;
        if (Map.Platform(A.Land.X, A.Land.Y) != A.Platform) { ++Bad; printf("area %d landing %d,%d is not on platform %d\n", A.Area, A.Land.X, A.Land.Y, A.Platform); }
        Last = A.Fuel;
        Seen[A.Area] |= 2;
    }
    printf("access from %d,%d (platform %d, area %d) in %.2f ms, fuel %d:\n", Sx, Sy, Acc.Platform, Acc.Area, BestMs, Jet.Fuel >> 16);
    printf("  ground: %d areas, %d px of standing ground\n", static_cast<int>(Acc.Ground.size()), GroundPx);
    printf("  jet pack: %d areas (%d landed in directly, %d not reachable by ground), %d px\n", static_cast<int>(Acc.Air.size()), Direct, OnlyAir, AirPx);
    printf("  against the pixel flood: %d platforms reached, %d it reaches and the mesh does not, %d cheaper than possible; cost %.3f of exact on average, %.3f at worst\n",
           Reached, Missed, Cheaper, Reached ? SumRatio / Reached : 1, WorstRatio);
    printf("  flights: %d legs, %d leave clear air\n", Legs, Blocked);
    for (const Nav::FAreaAccess& A : Acc.Air)
        if (Map.Areas[A.Area].Length >= 40)
            printf("    area %d (%d px): fuel %.1f, land at %d,%d%s%s\n", A.Area, Map.Areas[A.Area].Length, A.Fuel / 65536.0, A.Land.X, A.Land.Y, A.bDirect ? "" : ", then by ground",
                   A.bByGround ? "" : ", jet pack only");

    //Time limits: a shorter time never reaches more, nothing reached is later than the limit, and no limit gives the area's whole reach.
    {
        const double Times[] = {0, 90, 45, 20, 10, 5, 2, 0.5};
        int BeforeGround = -1, BeforeAir = -1;
        printf("by travel time (the default is the turn time, %d s):\n", Map.Rules.TurnSeconds);
        for (double Seconds : Times) {
            Nav::FAccess Timed = Nav::Access(Map, Air, Sx, Sy, Jet, Seconds);
            int Limit = Map.LimitFrames(Seconds), Ground = 0, ByAir = 0, Latest = 0;
            for (int Id = 0; Id < static_cast<int>(Map.Platforms.size()); ++Id) {
                const Nav::FPlatform& P = Map.Platforms[Id];
                for (int I = 0; I < P.Count; ++I) {
                    int G = Timed.Reach.Via[Id] == -2 ? -1 : Timed.Reach.FramesAt(Map, Id, P.X0 + I);
                    int A = Timed.AirReach.Via[Id] == -2 ? -1 : Timed.AirReach.FramesAt(Map, Id, P.X0 + I);
                    Ground += G >= 0;
                    ByAir += A >= 0;
                    Latest = std::max(Latest, std::max(G, A));
                }
                if (Timed.Flight.PlatformCost[Id] >= 0 && Limit >= 0 && Timed.Flight.PlatformFrames[Id] > Limit) ++Bad;
            }
            if (Limit >= 0 && Latest > Limit) ++Bad;
            if (BeforeGround >= 0 && (Ground > BeforeGround || ByAir > BeforeAir)) ++Bad;
            if (Seconds == 0 && Acc.Area >= 0 && Ground != Map.Areas[Acc.Area].Reach) ++Bad;
            BeforeGround = Ground;
            BeforeAir = ByAir;
            printf("  %5.1f s: ground %4d px in %2d areas, jet pack %4d px in %2d areas; latest arrival %.1f s\n", Seconds, Ground, static_cast<int>(Timed.Ground.size()), ByAir,
                   static_cast<int>(Timed.Air.size()), Latest / static_cast<double>(Map.Rules.Fps));
        }
        //Lethal drops: off by default, never fewer places with them, and what is reached without them keeps its rating.
        {
            int Lethal = 0, Wrong = 0;
            for (const Nav::FLink& Link : Map.Links) Lethal += Link.Kind == Nav::ELinkKind::LethalFall;
            int More = 0, Starts = 0;
            for (int Id = 0; Id < static_cast<int>(Map.Platforms.size()); ++Id) {
                const Nav::FPlatform& P = Map.Platforms[Id];
                Nav::FReach Safe = Nav::Reach(Map, P.X0, Map.PlatformY(P, P.X0), 0), All = Nav::Reach(Map, P.X0, Map.PlatformY(P, P.X0), 0, true);
                ++Starts;
                if (All.Reached < Safe.Reached) ++Wrong;
                More += All.Reached > Safe.Reached;
                for (int To = 0; To < static_cast<int>(Map.Platforms.size()); ++To) {
                    if (Safe.Via[To] >= 0 && Map.Links[Safe.Via[To]].Kind == Nav::ELinkKind::LethalFall) ++Wrong;
                    if (Safe.Via[To] != -2 && All.Need[To] != Safe.Need[To]) ++Wrong;
                    if (Safe.Via[To] == -2 && All.Via[To] != -2 && All.Need[To] != Nav::ELinkKind::LethalFall) ++Wrong;
                }
            }
            Bad += Wrong;
            printf("lethal drops: %d links; from %d of %d platforms they add places to get to; %d problems\n", Lethal, More, Starts, Wrong);
        }
        //Parachute drops: made again for a wind they match a whole build with it, leave the other links alone, land on dry ground and only add places.
        for (double Wind : {0.0, 0.1, -0.28, 0.28}) {
            const int W16 = static_cast<int>(Wind * 65536);
            Nav::FMap Windy = Map;
            auto Began = std::chrono::steady_clock::now();
            Windy.SetWind(W16);
            double WindMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Began).count();
            Nav::FRules WindRules = Rules;
            WindRules.Wind = W16;
            Nav::FMap Whole;
            Whole.Build(Grid, Nav::DefaultBody(), WindRules);
            int Wrong = 0, Chutes = 0, Others = 0, Drift = 0;
            if (Whole.Links.size() != Windy.Links.size()) ++Wrong;
            for (size_t I = 0; I < Windy.Links.size() && I < Whole.Links.size(); ++I) {
                const Nav::FLink& A = Windy.Links[I];
                const Nav::FLink& B = Whole.Links[I];
                if (A.Kind != B.Kind || A.X0 != B.X0 || A.Y0 != B.Y0 || A.X1 != B.X1 || A.Y1 != B.Y1 || A.From != B.From || A.To != B.To || A.Frames != B.Frames) ++Wrong;
            }
            for (const Nav::FLink& Link : Windy.Links) {
                if (Link.Kind != Nav::ELinkKind::Parachute) {
                    ++Others;
                    continue;
                }
                ++Chutes;
                const Nav::FPlatform& From = Windy.Platforms[Link.From];
                if (Link.X0 != From.X0 && Link.X0 != From.X0 + From.Count - 1) ++Wrong;
                if (Windy.Platforms[Link.To].bWet || Windy.Platform(Link.X1, Link.Y1) != Link.To || Link.Y1 - Link.Y0 <= Windy.MaxFall) ++Wrong;
                if (W16 == 0 && Link.X1 != Link.X0 + Link.Dir) ++Wrong;
                Drift = std::max(Drift, abs(Link.X1 - Link.X0));
            }
            int Plain = 0;
            for (const Nav::FLink& Link : Map.Links) Plain += Link.Kind != Nav::ELinkKind::Parachute;
            if (Plain != Others) ++Wrong;
            int More = 0;
            for (int Id = 0; Id < static_cast<int>(Windy.Platforms.size()); ++Id) {
                const Nav::FPlatform& P = Windy.Platforms[Id];
                Nav::FReach Safe = Nav::Reach(Windy, P.X0, Windy.PlatformY(P, P.X0), 0), With = Nav::Reach(Windy, P.X0, Windy.PlatformY(P, P.X0), 0, Nav::EDrops::Parachute);
                if (With.Reached < Safe.Reached) ++Wrong;
                More += With.Reached > Safe.Reached;
                for (int To = 0; To < static_cast<int>(Windy.Platforms.size()); ++To) {
                    if (Safe.Via[To] != -2 && With.Need[To] != Safe.Need[To]) ++Wrong;
                    if (Safe.Via[To] == -2 && With.Via[To] != -2 && With.Need[To] != Nav::ELinkKind::Parachute) ++Wrong;
                }
            }
            Bad += Wrong;
            printf("parachute drops at wind %5.2f: %d links made in %.2f ms, furthest %d px across; from %d platforms they add places; %d problems\n", Wind, Chutes, WindMs, Drift, More, Wrong);
        }
        Nav::FAccess Usual = Nav::Access(Map, Air, Sx, Sy, Jet), Turn = Nav::Access(Map, Air, Sx, Sy, Jet, Map.Rules.TurnSeconds);
        if (Usual.Reach.Limit != Map.Rules.TurnSeconds * Map.Rules.Fps || Usual.Air.size() != Turn.Air.size() || Usual.Reach.Reached != Turn.Reach.Reached) ++Bad;
    }

    //Sight lines: skipping across the air mesh's rectangles must give the answer a pixel by pixel walk gives.
    {
        std::vector<Nav::FPoint> Eyes, Targets;
        for (const Nav::FPlatform& P : Map.Platforms) {
            Eyes.push_back({P.X0 + P.Count / 2, Map.Ys[P.Ys + P.Count / 2]});
            for (int I = 0; I < P.Count; I += 8) Targets.push_back({P.X0 + I, Map.Ys[P.Ys + I]});
        }
        int Differ = 0, ClearLines = 0;
        Nav::FSightCost Fast, Plain;
        std::vector<uint8_t> Answers;
        auto Began = std::chrono::steady_clock::now();
        for (const Nav::FPoint& Eye : Eyes)
            for (const Nav::FPoint& Target : Targets) Answers.push_back(Nav::Sees(Map, &Air, Eye, Target, &Fast));
        double FastMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Began).count();
        Began = std::chrono::steady_clock::now();
        size_t At = 0;
        for (const Nav::FPoint& Eye : Eyes)
            for (const Nav::FPoint& Target : Targets) {
                bool bSees = Nav::Sees(Map, nullptr, Eye, Target, &Plain);
                Differ += bSees != (Answers[At++] != 0);
                ClearLines += bSees;
            }
        double PlainMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Began).count();
        int Lines = std::max(1, Fast.Lines);
        printf("sight: %d lines, %d clear, %d differ; with the air mesh %.2f us a line (%.1f pixels, %.1f rectangles), pixel by pixel %.2f us a line (%.1f pixels)\n",
               Fast.Lines, ClearLines, Differ, FastMs * 1000 / Lines, static_cast<double>(Fast.Pixels) / Lines, static_cast<double>(Fast.Rects) / Lines, PlainMs * 1000 / Lines, static_cast<double>(Plain.Pixels) / Lines);
        Bad += Differ;
    }

    //Blow holes in the land: recutting only the tiles around each must give the mesh a full build gives.
    {
        std::vector<uint8_t> Land = Bits;
        Nav::FGrid Changed = Grid;
        Changed.Bits = Land.data();
        Nav::FAirMesh Kept = Air;
        unsigned Seed = 99;
        int Differ = 0, Recut = 0;
        double UpdateMs = 0;
        for (int Hole = 0; Hole < 12; ++Hole) {
            Seed = Seed * 0x19660D + 0x3C6EF35F;
            int Cx = static_cast<int>((Seed >> 8) % static_cast<unsigned>(Map.W));
            Seed = Seed * 0x19660D + 0x3C6EF35F;
            int Cy = static_cast<int>((Seed >> 8) % static_cast<unsigned>(Map.H)), Radius = 20 + Hole * 4;
            for (int Y = std::max(0, Cy - Radius); Y <= std::min(Map.H - 1, Cy + Radius); ++Y)
                for (int X = std::max(0, Cx - Radius); X <= std::min(Map.W - 1, Cx + Radius); ++X)
                    if ((X - Cx) * (X - Cx) + (Y - Cy) * (Y - Cy) <= Radius * Radius && Grid.Bpp == 1) Land[static_cast<size_t>(Y) * Grid.Stride + (X >> 3)] &= ~(1 << (X & 7));
            Nav::FMap After;
            After.Build(Changed, Nav::DefaultBody(), Rules);
            Start = std::chrono::steady_clock::now();
            Recut += Kept.Update(After, Cx - Radius, Cy - Radius, Cx + Radius, Cy + Radius);
            UpdateMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Start).count();
            Nav::FAirMesh Full;
            Full.Build(After);
            bool bSame = Full.Rects.size() == Kept.Rects.size() && Full.Portals.size() == Kept.Portals.size();
            for (size_t K = 0; bSame && K < Full.Rects.size(); ++K)
                bSame = Full.Rects[K].X0 == Kept.Rects[K].X0 && Full.Rects[K].Y0 == Kept.Rects[K].Y0 && Full.Rects[K].X1 == Kept.Rects[K].X1 && Full.Rects[K].Y1 == Kept.Rects[K].Y1
                       && Full.Rects[K].PortalCount == Kept.Rects[K].PortalCount;
            for (size_t K = 0; bSame && K < Full.Portals.size(); ++K)
                bSame = Full.Portals[K].To == Kept.Portals[K].To && Full.Portals[K].X0 == Kept.Portals[K].X0 && Full.Portals[K].Y1 == Kept.Portals[K].Y1;
            Differ += !bSame;
        }
        Bad += Differ;
        printf("12 holes blown: %d tiles recut in all, %.2f ms a hole; %d of the updated meshes differ from a full build\n", Recut, UpdateMs / 12, Differ);
    }
    //Land against the top of the map: a worm stands on it above row 0, and a body stamped up there takes that ground away.
    {
        const int Sky = Nav::FMap::Sky, Slab = 200;
        std::vector<uint8_t> Land(static_cast<size_t>(Sky) * Grid.Stride, 0);
        Land.insert(Land.end(), Bits.begin(), Bits.end());
        Nav::FGrid Topped = Grid;
        Topped.Bits = Land.data() + static_cast<size_t>(Sky) * Grid.Stride;
        Topped.Sky = Sky;
        auto Set = [&](int X, int Y) { Land[static_cast<size_t>(Y + Sky) * Grid.Stride + (X >> 3)] |= static_cast<uint8_t>(1 << (X & 7)); };
        int At = -1;
        for (int X = 40; X + Slab + 40 < Map.W && At < 0; X += 20) {
            bool bClear = true;
            for (int Y = 0; Y < 40 && bClear; ++Y)
                for (int Dx = -30; Dx < Slab + 30 && bClear; Dx += 2) bClear = !Grid.Solid(X + Dx, Y);
            if (bClear) At = X;
        }
        int SkyProblems = At < 0 || Grid.Bpp != 1;
        if (!SkyProblems) {
            for (int Y = 0; Y < 6; ++Y)
                for (int X = At; X < At + Slab; ++X) Set(X, Y);
            Nav::FMap Top;
            Top.Build(Topped, Nav::DefaultBody(), Rules);
            int StandY = 0;
            while (StandY > -Sky && !(Top.Cell(At + Slab / 2, StandY) & Nav::ECell::Stand)) --StandY;
            int Id = Top.Platform(At + Slab / 2, StandY);
            if (StandY >= 0 || Id < 0 || Top.Platforms[Id].Count < Slab - 20) ++SkyProblems;
            Nav::FReach From = Nav::Reach(Top, At + 30, StandY, 0);
            if (Id < 0 || From.FramesAt(Top, Id, At + Slab - 30) < 0) ++SkyProblems;
            int Length = Id < 0 ? 0 : Top.Platforms[Id].Count;
            for (int Y = StandY - 8; Y <= StandY + 7; ++Y)
                for (int X = At + Slab / 2 - 5; X <= At + Slab / 2 + 5; ++X) Set(X, Y);
            Nav::FMap Split;
            Split.Build(Topped, Nav::DefaultBody(), Rules);
            int Left = Split.Platform(At + 30, StandY), Right = Split.Platform(At + Slab - 30, StandY);
            if (Left < 0 || Right < 0 || Left == Right || (Split.Cell(At + Slab / 2, StandY) & Nav::ECell::Free)) ++SkyProblems;
            printf("land at the top of the map: slab at x %d, worm stands at y %d on a platform %d px long, split in two by a body stamped above row 0: %s\n", At, StandY, Length,
                   Left != Right && Left >= 0 && Right >= 0 ? "yes" : "no");
        }
        printf("  %d problems\n", SkyProblems);
        Bad += SkyProblems;
    }
    printf("%s\n", Bad ? "PROBLEMS FOUND" : "all checks passed");

    //Picture: land in brown under the overlay, as a 24-bit BMP.
    std::vector<uint32_t> Image;
    Nav::Paint(Map, Image, true);
    //The air's outline in yellow, the flights in white, landings reached only by air in magenta.
    auto Dot = [&](int X, int Y, uint32_t Color) {
        if (X >= 0 && Y >= 0 && X < Map.W && Y < Map.H) Image[static_cast<size_t>(Y) * Map.W + X] = Color;
    };
    std::vector<uint32_t> Outline, Borders;
    Nav::PaintAir(Air, Map.W, Map.H, Outline, Borders);
    for (size_t I = 0; I < Image.size(); ++I)
        if (Outline[I]) Image[I] = Outline[I];
    for (const Nav::FAreaAccess& A : Acc.Air) {
        if (!A.bDirect) continue;
        std::vector<Nav::FPoint> Path = Nav::FlyPath(Air, Fl, A.Platform);
        for (size_t K = 1; K < Path.size(); ++K) {
            int Steps = std::max(abs(Path[K].X - Path[K - 1].X), abs(Path[K].Y - Path[K - 1].Y)) + 1;
            for (int T = 0; T <= Steps; ++T)
                Dot((Path[K - 1].X + (Path[K].X - Path[K - 1].X) * T / Steps) / 2, (Path[K - 1].Y + (Path[K].Y - Path[K - 1].Y) * T / Steps) / 2, A.bByGround ? 0xFFFFFFFF : 0xFFFF60FF);
        }
    }
    int Row = (Map.W * 3 + 3) & ~3;
    std::vector<uint8_t> Out(static_cast<size_t>(Row) * Map.H);
    for (int Y = 0; Y < Map.H; ++Y) {
        for (int X = 0; X < Map.W; ++X) {
            uint32_t Over = Image[static_cast<size_t>(Y) * Map.W + X], A = Over >> 24;
            uint8_t Base[3] = {static_cast<uint8_t>(Grid.Solid(X, Y) ? 40 : 90), static_cast<uint8_t>(Grid.Solid(X, Y) ? 70 : 60), static_cast<uint8_t>(Grid.Solid(X, Y) ? 120 : 50)};
            uint8_t* Px = &Out[static_cast<size_t>(Map.H - 1 - Y) * Row + X * 3];
            for (int C = 0; C < 3; ++C) Px[C] = static_cast<uint8_t>((((Over >> (C * 8)) & 0xFF) * A + Base[C] * (255 - A)) / 255);
        }
    }
    if (fopen_s(&F, Argv[2], "wb") != 0 || !F) return 3;
    uint32_t Size = static_cast<uint32_t>(Out.size());
    uint8_t Head[54] = {'B', 'M'};
    auto Put = [&](int At, uint32_t V) { for (int I = 0; I < 4; ++I) Head[At + I] = static_cast<uint8_t>(V >> (I * 8)); };
    Put(2, 54 + Size); Put(10, 54); Put(14, 40); Put(18, Map.W); Put(22, Map.H); Put(26, 1 | (24 << 16)); Put(34, Size);
    fwrite(Head, 1, 54, F);
    fwrite(Out.data(), 1, Out.size(), F);
    fclose(F);
    return Bad ? 4 : 0;
}
