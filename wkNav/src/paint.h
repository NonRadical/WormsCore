//The debug picture of a Nav::FMap: one ARGB pixel per world pixel.
#pragma once
#include <cstdint>
#include <algorithm>
#include <cstdlib>
#include <utility>
#include <vector>

#include "air.h"

namespace Nav {

const uint32_t ColorSolid = 0x40102030, ColorWet = 0x503060FF, ColorHazard = 0x60FF3020, ColorUnused = 0xFF808080;
const uint32_t ColorFloor = 0xFF20C020; //The floor under each standing position.
const uint32_t ColorDropPixels = 0xA0D0D0D0, ColorEdgeEnd = 0xFFFFFFFF;
//Areas with a way out take the cool colours, closed ones the pinks.
const uint32_t ColorArea[6] = {0xFF00E5FF, 0xFF4090FF, 0xFFA080FF, 0xFF20D0B0, 0xFFC0E0FF, 0xFF3060FF};
const uint32_t ColorClosed[2] = {0xFFFF40E0, 0xFFFF90C0};
const int MeshLiftPixels = 4;
//The air's outline and the borders between the air mesh's rectangles.
const uint32_t ColorAirMesh = 0xE0FFE080, ColorAirPortal = 0x7040C0FF;

inline uint32_t AreaColor(const FMap& Map, int Area) {
    return Map.Areas[Area].Closed() ? ColorClosed[Area & 1] : ColorArea[Area % 6];
}

//`bMesh` also draws the edges and drops, one pixel wide (the game overlay draws those as shapes instead).
inline void Paint(const FMap& Map, std::vector<uint32_t>& Image, bool bMesh = false) {
    Image.assign(static_cast<size_t>(Map.W) * Map.H, 0);
    int Foot = 1;
    for (const FBodyRow& Row : Map.Body.Rows) Foot = Row.Dy + 1 > Foot ? Row.Dy + 1 : Foot;
    auto Plot = [&](int X, int Y, uint32_t Color) {
        if (X >= 0 && Y >= 0 && X < Map.W && Y < Map.H) Image[static_cast<size_t>(Y) * Map.W + X] = Color;
    };
    for (int Y = 0; Y < Map.H; ++Y) {
        for (int X = 0; X < Map.W; ++X) {
            uint8_t Cell = Map.Cells[static_cast<size_t>(Y) * Map.W + X];
            if (Cell & ECell::Solid) Plot(X, Y, ColorSolid);
            else if ((Cell & ECell::Free) && (Cell & ECell::Hazard)) Plot(X, Y, ColorHazard);
            else if ((Cell & ECell::Free) && (Cell & ECell::Wet)) Plot(X, Y, ColorWet);
        }
    }
    //The exact standing positions, shown on the floor the worm rests on.
    for (int Y = 0; Y < Map.H; ++Y)
        for (int X = 0; X < Map.W; ++X)
            if (Map.Cells[static_cast<size_t>(Y) * Map.W + X] & ECell::Stand) Plot(X, Y + Foot, Map.Platform(X, Y) >= 0 && !Map.Platforms[Map.Platform(X, Y)].bWet ? ColorFloor : ColorUnused);
    if (!bMesh) return;
    for (const FLink& Link : Map.Links) {
        if (Link.Kind != ELinkKind::Fall) continue;
        for (int Y = Link.Y0 + Foot + 1; Y < Link.Y1 + Foot; ++Y) Plot(Link.X1, Y, ColorDropPixels);
    }
    for (const FEdge& Edge : Map.Edges) {
        uint32_t Color = AreaColor(Map, Edge.Area);
        const int Lift = Foot - MeshLiftPixels;
        int X = Edge.X0, Y = Edge.Y0, Dx = Edge.X1 - Edge.X0, Dy = abs(Edge.Y1 - Edge.Y0), Sy = Edge.Y1 > Edge.Y0 ? 1 : -1, Error = Dx - Dy;
        for (;;) {
            Plot(X, Y + Lift, Color);
            if (X == Edge.X1 && Y == Edge.Y1) break;
            int Twice = 2 * Error;
            if (Twice > -Dy) {
                Error -= Dy;
                ++X;
            }
            if (Twice < Dx) {
                Error += Dx;
                Y += Sy;
            }
        }
    }
    for (const FEdge& Edge : Map.Edges) {
        Plot(Edge.X0, Edge.Y0 + Foot - MeshLiftPixels, ColorEdgeEnd);
        Plot(Edge.X1, Edge.Y1 + Foot - MeshLiftPixels, ColorEdgeEnd);
    }
}

//The air as two pictures, one pixel per world pixel.
//The outline is every rectangle side that no portal covers, the portals are the borders between rectangles.
inline void PaintAir(const FAirMesh& Air, int W, int H, std::vector<uint32_t>& Outline, std::vector<uint32_t>& Borders) {
    Outline.assign(static_cast<size_t>(W) * H, 0);
    Borders.assign(static_cast<size_t>(W) * H, 0);
    auto Max = [](int A, int B) { return A > B ? A : B; };
    auto Min = [](int A, int B) { return A < B ? A : B; };
    auto Run = [&](std::vector<uint32_t>& Image, int X0, int Y0, int X1, int Y1, uint32_t Color) {
        X0 = Max(X0, 0);
        Y0 = Max(Y0, 0);
        X1 = Min(X1, W - 1);
        Y1 = Min(Y1, H - 1);
        for (int Y = Y0; Y <= Y1; ++Y)
            for (int X = X0; X <= X1; ++X) Image[static_cast<size_t>(Y) * W + X] = Color;
    };
    std::vector<std::pair<int, int>> Covered[4];
    for (const FAirRect& R : Air.Rects) {
        //Sides in the order left, right, top, bottom.
        for (auto& Side : Covered) Side.clear();
        for (int I = R.Portals; I < R.Portals + R.PortalCount; ++I) {
            const FAirPortal& P = Air.Portals[I];
            if (P.Dx) Covered[P.Dx > 0].push_back({P.Y0, P.Y1 + 1});
            else Covered[2 + (P.Dy > 0)].push_back({P.X0, P.X1 + 1});
            //Each border has a portal from both sides: the one going right or down is drawn.
            if (P.Dx > 0 || P.Dy > 0) Run(Borders, P.X0, P.Y0, P.X1, P.Y1, ColorAirPortal);
        }
        for (int Side = 0; Side < 4; ++Side) {
            const bool bUpright = Side < 2;
            const int Begin = bUpright ? R.Y0 : R.X0, End = (bUpright ? R.Y1 : R.X1) + 1;
            const int Fixed = Side == 0 ? R.X0 : Side == 1 ? R.X1 : Side == 2 ? R.Y0 : R.Y1;
            auto Open = [&](int From, int To) {
                if (To <= From) return;
                if (bUpright) Run(Outline, Fixed, From, Fixed, To - 1, ColorAirMesh);
                else Run(Outline, From, Fixed, To - 1, Fixed, ColorAirMesh);
            };
            std::sort(Covered[Side].begin(), Covered[Side].end());
            int At = Begin;
            for (const std::pair<int, int>& C : Covered[Side]) {
                Open(At, Min(C.first, End));
                At = Max(At, C.second);
            }
            Open(At, End);
        }
    }
}

}
