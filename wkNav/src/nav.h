//Navigation data for a WA level: where a worm's body fits, where it can stand, walkable platforms and the links between them.
//Pure and deterministic: it depends only on the land bits, the body mask and the rules handed in.
#pragma once
#include <cstdint>
#include <vector>

namespace Nav {

//The land's collision bits as WA keeps them (1 bit per pixel, lowest bit first, or 1 byte per pixel).
struct FGrid {
    const uint8_t* Bits = nullptr;
    int Stride = 0, W = 0, H = 0, Bpp = 1;
    int Sky = 0; //Rows the bits also hold above row 0 (before `Bits`), for obstacles standing above the map.
    bool Solid(int X, int Y) const {
        if (X < 0 || Y < -Sky || X >= W || Y >= H) return false;
        const uint8_t* Row = Bits + static_cast<ptrdiff_t>(Y) * Stride;
        return Bpp >= 8 ? Row[X] != 0 : ((Row[X >> 3] >> (X & 7)) & 1) != 0;
    }
};

//One row of the worm's collision mask: columns Left..Right at Dy, relative to the worm's position.
struct FBodyRow { int Dy, Left, Right; };
struct FBody { std::vector<FBodyRow> Rows; };
//The stock worm mask of WA 3.8.1 (9x16, position at column 4, row 9).
FBody DefaultBody();

//A zone around something that hurts when a worm comes near (a mine's trigger range, a flame): worm positions inside are not used.
struct FHazard {
    int X, Y, Rx, Ry;
    bool bDiamond; //|dx| + |dy| <= Rx instead of the box |dx| <= Rx, |dy| <= Ry.
    bool operator==(const FHazard& O) const { return X == O.X && Y == O.Y && Rx == O.Rx && Ry == O.Ry && bDiamond == O.bDiamond; }
};

//The box of a worm or oil drum stamped into the land.
struct FSolidBox { int Left, Top, Right, Bottom; };

//Movement constants, in WA's units (16.16 fixed point where noted).
struct FRules {
    int Step = 8;               //Most pixels one walk step climbs or drops.
    int Gravity = 0x3D70;       //16.16 pixels per frame, per frame.
    int MaxFallSpeed = 0x80000; //16.16: landing at this speed or more hurts.
    int JumpFrames = 64;        //A jump that has not landed by then is dropped.
    int JumpVx[3] = {0x24000, 0xC80B, 0x6C9F}; //16.16: the 60 degree jump, the 80 degree jump, the backflip.
    int JumpVy[3] = {-0x3E5A9, -0x46E7F, -0x5FCF9};
    int FlatReach = 3, FlatRise = 4; //A jump starts and ends on ground walkable this far, this level.
    int WaterY = 0x7FFFFFF; //Water level in world pixels.
    int WaterMargin = 16;   //Positions closer than this to the water are not used.
    //Time.
    //WA steps its world 50 times a second.
    int Fps = 50;
    int TurnSeconds = 45;         //The scheme's turn time, 0 when turns are not timed; the default limit of a query.
    int WalkFrames = 0x1DA13;     //16.16 frames per pixel walked: WA's walk cycle covers 9 px in 0x10000 / 0xF5C frames.
    std::vector<FHazard> Hazards; //Zones to keep out of.
    std::vector<FSolidBox> Solids; //No jump ends on one of these: a worm that comes down on another worm does not stay where land would hold it.
    int JumpClear = 1;            //Pixels to either side a jump keeps from land while it is clear of the ground: a worm takes off a pixel from where it was planned to.
    int JumpWait = 21;            //Frames between the jump key and leaving the ground (measured in the game, not read from it).
    //The parachute: it opens by itself when a fall reaches MaxFallSpeed, then each frame adds gravity and wind and keeps ChuteKeep of the speed.
    int Wind = 0;                 //16.16 pixels per frame, per frame; it changes every turn.
    int ChuteKeep = 0xCCCC;       //16.16 share of the speed kept each frame under the parachute (measured: 0.8).
    int ChuteLand = 12;           //Frames a worm takes to stand after landing under one (measured).
    int ChuteFrames = 2000;       //A descent that has not landed by then is dropped.
};

namespace ECell {
enum Type : uint8_t {
    Solid = 1, //Land pixel.
    Free = 2,  //A worm positioned here touches no land.
    Stand = 4, //ECell::Free and resting on land.
    Wet = 8,   //Too close to the water.
    Hazard = 16, //Inside a hazard zone.
    Avoid = Wet | Hazard, //A worm here can leave, but no move ends or passes here.
};
}

//ELinkKind::LethalFall: a drop off a platform's end high enough to cost the worm any health at all (it need not kill).
//Whether to take one is the caller's choice.
//ELinkKind::Parachute: the same drop with the parachute, which opens by itself and drifts with the wind: it lands elsewhere, unhurt, and takes longer.
//These links depend on FRules::Wind and are made again when it changes (FMap::SetWind).
namespace ELinkKind {
//Backflip is the jump-up key twice: nearly straight up and a little backward, far higher than the other two jumps.
//FReach::Need compares these: Parachute sits before LethalFall, the harder of the two to ask of a worm.
enum Type : uint8_t { Walk, Fall, Jump, JumpUp, Parachute, LethalFall, Backflip, Count };
}
//Which drops over the safe height a search may use.
namespace EDrops {
enum Type : unsigned { None = 0, Lethal = 1, Parachute = 2 };
}
const unsigned SafeMoves = 1u << ELinkKind::Walk | 1u << ELinkKind::Fall | 1u << ELinkKind::Jump | 1u << ELinkKind::JumpUp | 1u << ELinkKind::Backflip;
const ELinkKind::Type JumpKinds[3] = {ELinkKind::Jump, ELinkKind::JumpUp, ELinkKind::Backflip}; //In the order of FRules::JumpVx.
//The link kinds a search uses with these drops allowed (bits of EDrops).
inline unsigned MovesWith(unsigned Drops) {
    return SafeMoves | (Drops & EDrops::Lethal ? 1u << ELinkKind::LethalFall : 0) | (Drops & EDrops::Parachute ? 1u << ELinkKind::Parachute : 0);
}
inline bool IsJump(int Kind) { return Kind == ELinkKind::Jump || Kind == ELinkKind::JumpUp || Kind == ELinkKind::Backflip; }
//The index into FRules::JumpVx of a jump link's kind.
inline int JumpIndex(int Kind) { return Kind == ELinkKind::Backflip ? 2 : Kind == ELinkKind::JumpUp ? 1 : 0; }

struct FPoint { int X, Y; };

//A one-way move from one platform to another.
struct FLink {
    uint8_t Kind;
    int8_t Dir;     //-1 left, +1 right.
    int16_t X0, Y0; //Where the move starts.
    int16_t X1, Y1; //Where it ends.
    int From, To;   //Platform indices.
    int Frames;     //How long the move takes.
};

//What lies off a platform's end where the ground stops.
namespace ELedge {
enum Type : uint8_t { Drop, Fall, Water }; //A drop that costs no health, a fall that does, and a fall into the water or off the map.
}

//A platform's end with nothing to step onto: where a worm walks off, and where a thing let go there falls from.
struct FLedge {
    int16_t X, Y;         //The standing position at the end.
    int16_t LandX, LandY; //Where a worm that steps off comes to rest; the water line for ELedge::Water.
    int Platform;
    int8_t Dir;           //-1 off the left end, +1 off the right.
    uint8_t Kind;
    int Depth() const { return LandY - Y; }
};

//A ledge found from a standing position by walking toward it.
struct FLedgeNear {
    int Ledge = -1;
    int Distance = 0; //Columns walked to the end.
    int Descent = 0;  //Pixels the end lies below the position: ground that slopes down to the ledge.
};

//A run of standing positions, one per column, that a worm walks along in both directions.
struct FPlatform {
    int X0, Count; //Columns X0 .. X0+Count-1.
    int Ys;        //Index of the first column's y in FMap::Ys.
    int Links, LinkCount; //Its outgoing links in FMap::Links.
    int Edges, EdgeCount; //Its straight stretches in FMap::Edges, left to right.
    int Area;
    bool bWet; //Too close to the water or in a hazard zone: a worm standing there can leave, but nothing leads onto it.
};

//A straight stretch of a platform.
//Edges and areas are the simplified picture for deciding where to go; whether a move works is still settled on the cells (walk, fall, jump).
struct FEdge {
    int16_t X0, Y0, X1, Y1; //Standing positions at its ends, X0 <= X1; neighbours on a platform share an end.
    int Platform, Area;
    uint8_t Headroom; //Least free height above its standing positions, in pixels, capped at 255.
    uint8_t Sky;      //Percent of its columns with nothing but air above.
    int Length() const { return X1 - X0 + 1; }
};

//Platforms a worm can move between in both directions.
struct FArea {
    int Platforms, Edges;
    int Length;         //Standing columns.
    int Exits, Entries; //Links to and from other areas.
    int Reach;          //Standing columns a worm here can get to, its own included.
    int16_t Left, Top, Right, Bottom;
    bool Closed() const { return Exits == 0; } //No way out by walking, dropping or jumping.
};

struct FMap {
    int W = 0, H = 0;
    FBody Body;
    FRules Rules;
    int MaxFall = 0; //Longest drop in pixels that lands under MaxFallSpeed.
    //How many pixels a drop is over the highest safe one: 0 for a safe drop, 1 for a lethal one that only just hurts.
    int OverSafeDrop(const FLink& Link) const { return Link.Kind == ELinkKind::LethalFall ? Link.Y1 - Link.Y0 - MaxFall : 0; }
    static const int Sky = 32; //Rows kept above the map: open air there unless an obstacle is stamped in.
    std::vector<uint8_t> Cells;  //ECell flags, W*(H+Sky), the sky rows first: use Index.
    std::vector<int> PlatformAt; //Platform index of each ECell::Stand cell, -1 elsewhere, laid out like Cells.
    size_t Index(int X, int Y) const { return static_cast<size_t>(Y + Sky) * W + X; }
    std::vector<int16_t> Ys;
    std::vector<FPlatform> Platforms;
    std::vector<FLink> Links; //Sorted by `From`.
    std::vector<FEdge> Edges; //Grouped by platform.
    std::vector<FArea> Areas;
    std::vector<FLedge> Ledges;
    std::vector<int> LedgeAt; //Per platform its left and right ledge in Ledges, -1 for none.
    //The nearest ledge that hurts or drowns on one side of a standing position, within so many columns of walking; a safe drop or a wall on the way ends the search.
    bool NearLedge(int X, int Y, int Dir, int Within, FLedgeNear* Out) const;
    int EdgeTolerance = 2; //An edge strays at most this many pixels from the standing positions.

    void Build(const FGrid& Grid, const FBody& Body, const FRules& Rules);

    uint8_t Cell(int X, int Y) const { return X < 0 || Y < -Sky || X >= W || Y >= H ? 0 : Cells[Index(X, Y)]; }
    int Platform(int X, int Y) const { return X < 0 || Y < -Sky || X >= W || Y >= H ? -1 : PlatformAt[Index(X, Y)]; }
    int PlatformY(const FPlatform& P, int X) const { return Ys[P.Ys + (X - P.X0)]; }
    //Index of the edge of platform `Id` that covers column X, -1 when X is off the platform.
    int EdgeAt(int Id, int X) const;
    //True when the worm's mask at (X, Y) touches no land; positions outside the map count.
    bool IsFree(int X, int Y) const;
    //One walk step as WA does it: 1 moved (X, Y updated), 0 blocked, -1 no ground (X updated).
    int Walk(int& X, int& Y, int Dir) const;
    //Drop straight down from a free position to where the worm rests; false when there is no landing in the map.
    bool Fall(int X, int& Y) const;
    //WA's "flat enough to jump" test.
    bool Flat(int X, int Y) const;
    //Fly a jump (kind 0 or 1) from a standing position; true with the landing when it lands unhurt.
    bool Jump(int X, int Y, int Dir, int Kind, FPoint* Landing, std::vector<FPoint>* Path = nullptr, int* Frames = nullptr) const;
    int Sweep(int& X, int& Y, int Vx, int Vy) const;
    bool JumpLands(int X, int Y, int Vx, int Vy, FPoint* Landing, int* Frames) const;
    bool JumpSure(int X, int Y, int Vx, int Vy, FPoint* Landing, int* Frames) const;
    //Fall from rest at a free position with the parachute selected; true with the landing when it opens and the worm lands on usable ground.
    //`Open` gets where it opens.
    bool Chute(int X, int Y, FPoint* Landing, int* Frames, FPoint* Open = nullptr, std::vector<FPoint>* Path = nullptr) const;
    //Make the parachute links again for another wind; nothing else in the map depends on it.
    void SetWind(int Wind);
    //Frames to walk this many pixels across, and to drop this many pixels from rest.
    int WalkTime(int Pixels) const { return static_cast<int>((static_cast<long long>(Pixels < 0 ? -Pixels : Pixels) * Rules.WalkFrames + 0xFFFF) >> 16); }
    int FallTime(int Pixels) const;
    //A query's time limit in frames from seconds: negative means the turn time, 0 no limit (the result is then -1).
    int LimitFrames(double Seconds) const;

private:
    int Pad = 0, Pw = 0;
    std::vector<uint8_t> Run; //Open pixels to the right of each pixel (capped), with a border of `Pad`.
    bool SpanOpen(int Left, int Right, int Y) const;
    void BuildEdges();
    void AddChuteLinks();
    void AddLedges();
    void IndexLinks();
    void BuildAreas();
};

//Somewhere a worm arrives on a platform, and when; from there it walks the platform both ways.
struct FArrival {
    int Platform, X;
    int Frames; //Time since the query's start.
    int Via;    //Link used to arrive, -1 for a start.
    int Origin; //The start this descends from (its number in the list of starts).
};
struct FStart { int Platform, X, Frames; };
//A link a search must not use: a move that just failed in the game, named by its kind and where it starts.
struct FBan { int Kind, X, Y; };
typedef std::vector<FBan> FBans;

//What a worm standing at one spot can get to within a time limit.
struct FReach {
    int Start = -1;            //Platform the worm is on, -1 when it is not standing anywhere.
    int Limit = -1;            //Frames allowed, -1 without a limit.
    std::vector<int> Via;      //Per platform: link used to arrive, -1 the start, -2 not reached.
    std::vector<uint8_t> Need; //Per reached platform: hardest move needed (ELinkKind::Walk also for the start, ELinkKind::Jump for any jump, then ELinkKind::Parachute, ELinkKind::LethalFall last).
    std::vector<int> Frames;   //Per platform: earliest arrival, -1 not reached.
    std::vector<int> Origin;   //Per platform: the start its earliest arrival descends from, -1 not reached.
    std::vector<FArrival> Arrivals; //Every arrival that is not beaten by walking over from another, grouped by platform.
    std::vector<int> First; //Per platform: its first arrival; one more entry than platforms.
    int Reached = 0;
    //Frames until the worm can stand on column X of a platform, -1 when not within the limit.
    int FramesAt(const FMap& Map, int Platform, int X) const;
};
//`Seconds`: how long the worm may travel; negative takes the turn time of the rules, 0 is no limit.
//`Drops` (bits of EDrops): also use the parachute drops (the worm has one) and the drops that hurt (it does not mind).
//The search goes on from where they land.
FReach Reach(const FMap& Map, int X, int Y, double Seconds = -1, unsigned Drops = EDrops::None, const FBans* Bans = nullptr);
//The same from any number of starts (each with the time already spent), using only link kinds in `Kinds` (bit per ELinkKind).
FReach ReachFrom(const FMap& Map, const std::vector<FStart>& Starts, unsigned Kinds, int LimitFrames, const FBans* Bans = nullptr);

}
