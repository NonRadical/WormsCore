#include "sight.h"

#include <algorithm>
#include <cstdlib>

namespace Nav {

namespace {

struct FBox {
    int X0, Y0, X1, Y1;
    bool Holds(int X, int Y) const { return X >= X0 && X <= X1 && Y >= Y0 && Y <= Y1; }
};

FBox BodyBox(const FMap& Map, FPoint At) {
    int Left = 0, Right = 0, Top = 0, Bottom = 0;
    for (const FBodyRow& Row : Map.Body.Rows) {
        Left = std::min(Left, Row.Left);
        Right = std::max(Right, Row.Right);
        Top = std::min(Top, Row.Dy);
        Bottom = std::max(Bottom, Row.Dy);
    }
    return {At.X + Left, At.Y + Top, At.X + Right, At.Y + Bottom};
}

//The last step at or after the current one whose coordinate is still within Low..High.
//`Step` is the 16.16 advance per step and `From` the coordinate at step 0.
long long LastInside(long long Step, int From, int Low, int High, long long Most) {
    if (Step > 0) return std::min(Most, ((static_cast<long long>(High + 1 - From) << 16) - 0x8000 - 1) / Step);
    if (Step < 0) return std::min(Most, (0x8000 - (static_cast<long long>(Low - From) << 16)) / -Step);
    return Most;
}

bool SeesFrom(const FMap& Map, const FAirMesh* Air, FPoint Eye, const FBox& Own, FPoint Target, FSightCost* Cost) {
    const int Dx = Target.X - Eye.X, Dy = Target.Y - Eye.Y, Count = std::max(abs(Dx), abs(Dy));
    if (Cost) ++Cost->Lines;
    if (Count == 0) return true;
    const long long StepX = (static_cast<long long>(Dx) << 16) / Count, StepY = (static_cast<long long>(Dy) << 16) / Count;
    for (long long I = 0; I <= Count;) {
        const int X = Eye.X + static_cast<int>((StepX * I + 0x8000) >> 16), Y = Eye.Y + static_cast<int>((StepY * I + 0x8000) >> 16);
        const int Rect = Air ? Air->RectAt(X, Y) : -1;
        if (Rect >= 0) {
            //Everything in a rectangle is clear, so the line goes on from where it leaves.
            const FAirRect& R = Air->Rects[Rect];
            I = std::min(LastInside(StepX, Eye.X, R.X0, R.X1, Count), LastInside(StepY, Eye.Y, R.Y0, R.Y1, Count)) + 1;
            if (Cost) ++Cost->Rects;
            continue;
        }
        if (Cost) ++Cost->Pixels;
        if ((Map.Cell(X, Y) & ECell::Solid) && !Own.Holds(X, Y)) return false;
        ++I;
    }
    return true;
}

}

bool Sees(const FMap& Map, const FAirMesh* Air, FPoint Eye, FPoint Target, FSightCost* Cost) {
    return SeesFrom(Map, Air, Eye, BodyBox(Map, Eye), Target, Cost);
}

FExposure Exposure(const FMap& Map, const FAirMesh* Air, const FReach& Reach, const std::vector<FPoint>& Eyes, int Step) {
    FExposure Out;
    Step = std::max(1, Step);
    std::vector<FBox> Own;
    for (const FPoint& Eye : Eyes) Own.push_back(BodyBox(Map, Eye));
    auto Seen = [&](int X, int Y) {
        ++Out.Samples;
        for (size_t E = 0; E < Eyes.size(); ++E)
            if (SeesFrom(Map, Air, Eyes[E], Own[E], {X, Y}, &Out.Cost)) return true;
        return false;
    };
    auto Add = [&](int Id, int X0, int X1, bool bSeen) {
        (bSeen ? Out.SeenColumns : Out.HiddenColumns) += X1 - X0 + 1;
        if (!Out.Spans.empty() && Out.Spans.back().Platform == Id && Out.Spans.back().X1 + 1 == X0 && Out.Spans.back().bSeen == bSeen) Out.Spans.back().X1 = X1;
        else Out.Spans.push_back({Id, X0, X1, bSeen});
    };
    for (int Id = 0; Id < static_cast<int>(Map.Platforms.size()); ++Id) {
        if (Id >= static_cast<int>(Reach.Via.size()) || Reach.Via[Id] == -2) continue;
        const FPlatform& P = Map.Platforms[Id];
        for (int I = 0; I < P.Count;) {
            if (Reach.FramesAt(Map, Id, P.X0 + I) < 0) {
                ++I;
                continue;
            }
            int End = I;
            while (End + 1 < P.Count && Reach.FramesAt(Map, Id, P.X0 + End + 1) >= 0) ++End;
            //Each tested column speaks for the columns up to the next one; the stretch's last column is tested for itself.
            for (int At = I; At < End; At += Step) Add(Id, P.X0 + At, P.X0 + std::min(At + Step, End) - 1, Seen(P.X0 + At, Map.Ys[P.Ys + At]));
            Add(Id, P.X0 + End, P.X0 + End, Seen(P.X0 + End, Map.Ys[P.Ys + End]));
            I = End + 1;
        }
    }
    return Out;
}

}
