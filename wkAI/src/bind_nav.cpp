//The Lua table `nav`: where a worm can go, how it gets there and what other worms see of it.
//The data is wkNav's; this module runs the queries on it with its own copy of the code.
#include "internal.h"
#include "game.h"
#include "move.h"
#include "shot.h"
#include "torch.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>
#include <vector>

#include "../../wkNav/src/nav.h"
#include "../../wkNav/src/air.h"
#include "../../wkNav/src/sight.h"
#include "../../wkNav/src/wkNav.h"

namespace {
const char* const ReachType = "nav.reach";
const char* const SetType = "nav.set";
const char* const SeenType = "nav.seen";
const int DefaultSpotStep = 8, DefaultSightStep = 4;
const int SnapDown = 48, SnapUp = 16; //How far from a point a standing position is looked for, below and above.
const int MaxRouteMoves = 256;
const int RetreatPlanPercent = 60; //Share of the retreat time a plan counts on after a drop: flights have run up to a third over their estimate.

typedef int (__cdecl* FAcquire)(FWkNavData*);
typedef void (__cdecl* FRelease)(void*);
typedef int (__cdecl* FRequest)();
FAcquire Acquire = nullptr;
FRelease Release = nullptr;
FRequest Request = nullptr;

bool FindNav() {
    if (Acquire) return true;
    HMODULE Module = GetModuleHandleA("wkNav.dll");
    if (!Module) return false;
    Request = reinterpret_cast<FRequest>(GetProcAddress(Module, "wkNav_Request"));
    Release = reinterpret_cast<FRelease>(GetProcAddress(Module, "wkNav_Release"));
    FAcquire Found = reinterpret_cast<FAcquire>(GetProcAddress(Module, "wkNav_Acquire"));
    if (!Request || !Release || !Found) return false;
    Acquire = Found;
    return true;
}

//wkNav's data as it was at one moment, kept alive for as long as something uses it.
struct FSnapshot {
    void* Handle = nullptr;
    const Nav::FMap* Map = nullptr;
    const Nav::FAirMesh* Air = nullptr;
    Nav::FJetpack Jet;
    const FWkNavObstacle* Obstacles = nullptr; //What is stamped into the map's land.
    int ObstacleCount = 0;
    int Users = 0;
};

//Null with the reason in `Why` when there is no data to take.
FSnapshot* TrySnapshot(const char** Why) {
    *Why = "wkNav.dll is not loaded, or is too old for this module";
    if (!FindNav()) return nullptr;
    FWkNavData Data = {};
    *Why = "the navigation data is not built yet (check nav.ready() first)";
    if (!Acquire(&Data)) return nullptr;
    if (Data.MapSize != static_cast<int>(sizeof(Nav::FMap)) || Data.AirSize != static_cast<int>(sizeof(Nav::FAirMesh))) {
        Release(Data.Handle);
        *Why = "wkNav.dll and wkAI.dll were built from different sources";
        return nullptr;
    }
    FSnapshot* Snap = new FSnapshot;
    Snap->Handle = Data.Handle;
    Snap->Map = static_cast<const Nav::FMap*>(Data.Map);
    Snap->Air = static_cast<const Nav::FAirMesh*>(Data.Air);
    Snap->Obstacles = Data.Obstacles;
    Snap->ObstacleCount = Data.ObstacleCount;
    Snap->Jet.Fuel = Data.JetFuel;
    if (Data.JetSpeed > 0) {
        Snap->Jet.MaxSpeed = Data.JetSpeed;
        Snap->Jet.Cruise = Data.JetSpeed / 2;
    }
    return Snap;
}

FSnapshot* TakeSnapshot(lua_State* L) {
    const char* Why = "";
    FSnapshot* Snap = TrySnapshot(&Why);
    if (!Snap) luaL_error(L, "%s", Why);
    return Snap;
}

void Drop(FSnapshot* Snap) {
    if (!Snap || --Snap->Users > 0) return;
    Release(Snap->Handle);
    delete Snap;
}

//Uses a snapshot for the length of one call, also when the call ends in a Lua error.
struct FHold {
    FSnapshot* Snap;
    explicit FHold(FSnapshot* S) : Snap(S) { ++Snap->Users; }
    ~FHold() { Drop(Snap); }
    FHold(const FHold&) = delete;
    FHold& operator=(const FHold&) = delete;
};

struct FLuaReach {
    FSnapshot* Snap = nullptr;
    int WormId = -1; //The worm the reach was made for, -1 when it was made for a bare position.
    int X = 0, Y = 0;
    double Seconds = -1;
    unsigned Drops = Nav::EDrops::None; //The drops over the safe height it may use: with the parachute, and bare.
    Nav::FJetpack Jet;
    Nav::FReach Ground;
    bool bAirDone = false;
    Nav::FAccess Access; //Filled on first use of the air set.
    //With a drop point the air set is what the worm gets to after letting a weapon go there: within the retreat time, with no fuel counted.
    bool bDrop = false, bDropReached = false;
    const char* DropProblem = ""; //Why the worm cannot fly to the drop point.
    Nav::FPoint Drop = {0, 0};
    double RetreatSeconds = 0;
    Nav::FFlightPlan ToDrop;

    const Nav::FMap& Map() const { return *Snap->Map; }
    void NeedAir() {
        if (bAirDone) return;
        bAirDone = true;
        if (!bDrop) {
            Access = Nav::Access(*Snap->Map, *Snap->Air, X, Y, Jet, Seconds, Drops);
            return;
        }
        int After = static_cast<int>(RetreatSeconds * Map().Rules.Fps * RetreatPlanPercent / 100);
        int Result = Nav::AccessVia(*Snap->Map, *Snap->Air, X, Y, Jet, Drop, Seconds, After, Drops, &Access, &ToDrop);
        bDropReached = Result == 0;
        DropProblem = Result == 1 ? "blocked" : Result == 2 ? "out_of_range" : "";
    }
    //The whole flight to a landing: through the drop point when there is one.
    bool PlanFlight(Nav::FPoint Landing, Nav::FFlightPlan* Plan) {
        NeedAir();
        if (!bDrop) return Nav::FlyTo(Map(), *Snap->Air, Access.Flight, Jet, Landing, Plan);
        Nav::FFlightPlan After;
        if (!bDropReached || !Nav::FlyTo(Map(), *Snap->Air, Access.Flight, Jet, Landing, &After) || After.Path.size() < 3) return false;
        //The second flight starts with the drop point twice, as where it stands and where it takes off.
        *Plan = ToDrop;
        Plan->Path.insert(Plan->Path.end(), After.Path.begin() + 2, After.Path.end());
        Plan->Frames += After.Frames;
        return true;
    }
    static int FramesIn(const Nav::FReach& R, const Nav::FMap& M, int Platform, int Column) {
        return R.First.size() != M.Platforms.size() + 1 ? -1 : R.FramesAt(M, Platform, Column);
    }
    //When the worm can stand on a column by this set, -1 when the column is not in it.
    //The air set holds only what the ground set does not.
    int Frames(bool bAir, int Platform, int Column) {
        int ByGround = FramesIn(Ground, Map(), Platform, Column);
        if (!bAir) return ByGround;
        //After a drop every spot counts, also one the worm could have walked to.
        if (ByGround >= 0 && !bDrop) return -1;
        NeedAir();
        return FramesIn(Access.AirReach, Map(), Platform, Column);
    }
};

struct FLuaSet {
    FLuaReach* Reach;
    bool bAir;
};

struct FSpan {
    int Platform, X0, X1;
    int Frames; //Earliest arrival on any of its columns, -1 unknown.
};

//The stretches of each platform that are in a set, left to right.
void SetSpans(FLuaSet* Set, int Area, std::vector<FSpan>& Out) {
    const Nav::FMap& Map = Set->Reach->Map();
    for (int Id = 0; Id < static_cast<int>(Map.Platforms.size()); ++Id) {
        const Nav::FPlatform& P = Map.Platforms[Id];
        if (Area >= 0 && P.Area != Area) continue;
        for (int I = 0; I < P.Count;) {
            int When = Set->Reach->Frames(Set->bAir, Id, P.X0 + I);
            if (When < 0) {
                ++I;
                continue;
            }
            int End = I, Best = When;
            for (;;) {
                int Next = End + 1 < P.Count ? Set->Reach->Frames(Set->bAir, Id, P.X0 + End + 1) : -1;
                if (Next < 0) break;
                Best = std::min(Best, Next);
                ++End;
            }
            Out.push_back({Id, P.X0 + I, P.X0 + End, Best});
            I = End + 1;
        }
    }
}

//The standing position at or near a point in its column; false when there is none.
bool SnapToGround(const Nav::FMap& Map, int X, int& Y, int* Platform) {
    for (int D = 0; D <= SnapDown; ++D) {
        int Id = Map.Platform(X, Y + D);
        if (Id < 0 && D <= SnapUp) {
            Id = Map.Platform(X, Y - D);
            if (Id >= 0) D = -D;
        }
        if (Id < 0) continue;
        Y += D;
        *Platform = Id;
        return true;
    }
    return false;
}

void SetInt(lua_State* L, const char* Name, lua_Integer Value) {
    lua_pushinteger(L, Value);
    lua_setfield(L, -2, Name);
}

void SetBool(lua_State* L, const char* Name, bool bValue) {
    lua_pushboolean(L, bValue);
    lua_setfield(L, -2, Name);
}

void PushPoint(lua_State* L, int X, int Y) {
    lua_createtable(L, 0, 2);
    SetInt(L, "x", X);
    SetInt(L, "y", Y);
}

void PushSpan(lua_State* L, const Nav::FMap& Map, const FSpan& Span) {
    const Nav::FPlatform& P = Map.Platforms[Span.Platform];
    lua_createtable(L, 0, 8);
    SetInt(L, "platform", Span.Platform);
    SetInt(L, "area", P.Area);
    SetInt(L, "x0", Span.X0);
    SetInt(L, "x1", Span.X1);
    SetInt(L, "y0", Map.PlatformY(P, Span.X0));
    SetInt(L, "y1", Map.PlatformY(P, Span.X1));
    if (Span.Frames >= 0) SetInt(L, "frames", Span.Frames);
}

void PushSpot(lua_State* L, const Nav::FMap& Map, int Platform, int X, int Frames) {
    const Nav::FPlatform& P = Map.Platforms[Platform];
    lua_createtable(L, 0, 5);
    SetInt(L, "x", X);
    SetInt(L, "y", Map.PlatformY(P, X));
    SetInt(L, "platform", Platform);
    SetInt(L, "area", P.Area);
    if (Frames >= 0) SetInt(L, "frames", Frames);
}

const char* KindName(int Kind) {
    switch (Kind) {
    case Nav::ELinkKind::Fall: return "drop";
    case Nav::ELinkKind::Jump: return "jump";
    case Nav::ELinkKind::JumpUp: return "high_jump";
    case Nav::ELinkKind::Backflip: return "backflip";
    case Nav::ELinkKind::LethalFall: return "lethal_drop";
    case Nav::ELinkKind::Parachute: return "parachute_drop";
    default: return "walk";
    }
}

const char* NeedName(int Need) {
    return Nav::IsJump(Need) ? "jump" : KindName(Need);
}

FLuaSet* CheckSet(lua_State* L, int Index) {
    return static_cast<FLuaSet*>(luaL_checkudata(L, Index, SetType));
}

//nav.ready(): true once the data matches the land as it is now.
int NavReady(lua_State* L) {
    lua_pushboolean(L, FindNav() && Request() == 1);
    return 1;
}

//nav.reach(worm, {seconds=, lethal_drops=, parachute=, fuel=, drop_at=, retreat_seconds=}).
//A worm with a parachute uses the parachute drops as ground moves unless parachute = false.
//With drop_at (an air position) the air set is where the worm can end up after flying there and letting a weapon go.
int NavReach(lua_State* L) {
    int X = 0, Y = 0;
    luaL_argcheck(L, ToPosition(L, 1, &X, &Y), 1, "a worm or a position {x=, y=} is expected");
    //The time left on the turn clock; the scheme's whole turn time when the clock cannot be read or is not running.
    double Seconds = TurnSecondsLeft();
    if (Seconds <= 0) Seconds = -1;
    bool bLethal = false, bSeconds = false;
    BYTE* Entity = WormById(ToWormId(L, 1));
    bool bChute = Entity && Game::Ammo(Entity, Game::WeaponParachute) != 0;
    double Fuel = -1, FuelScale = 1, Retreat = RetreatSeconds(true);
    bool bDrop = false;
    int DropX = 0, DropY = 0;
    if (lua_istable(L, 2)) {
        lua_getfield(L, 2, "drop_at");
        bDrop = ToPosition(L, -1, &DropX, &DropY);
        luaL_argcheck(L, bDrop || lua_isnil(L, -1), 2, "drop_at must be a position {x=, y=}");
        if (lua_getfield(L, 2, "retreat_seconds") == LUA_TNUMBER) Retreat = lua_tonumber(L, -1);
        lua_pop(L, 2);
        if (lua_getfield(L, 2, "seconds") == LUA_TNUMBER) {
            Seconds = lua_tonumber(L, -1);
            bSeconds = true;
        }
        lua_getfield(L, 2, "lethal_drops");
        bLethal = lua_toboolean(L, -1) != 0;
        if (lua_getfield(L, 2, "fuel") == LUA_TNUMBER) Fuel = lua_tonumber(L, -1);
        if (lua_getfield(L, 2, "parachute") == LUA_TBOOLEAN) bChute = lua_toboolean(L, -1) != 0;
        if (lua_getfield(L, 2, "fuel_scale") == LUA_TNUMBER) FuelScale = std::max(0.0, lua_tonumber(L, -1));
        lua_pop(L, 5);
    }
    //Agility: a worm with stats plans with half the time at 0 and all of it at 100, unless the script names the time.
    FWormStats Stats;
    if (!bSeconds && Seconds > 0 && Entity && StatsOf(Entity, &Stats)) Seconds *= 0.5 + Stats.Agi / 200.0;
    FSnapshot* Snapshot = TakeSnapshot(L);
    FLuaReach* Reach = new (lua_newuserdatauv(L, sizeof(FLuaReach), 1)) FLuaReach;
    Reach->Snap = Snapshot;
    ++Snapshot->Users;
    luaL_setmetatable(L, ReachType);
    Reach->WormId = ToWormId(L, 1);
    Reach->X = X;
    Reach->Y = Y;
    Reach->Seconds = Seconds;
    Reach->Drops = (bLethal ? Nav::EDrops::Lethal : 0u) | (bChute ? Nav::EDrops::Parachute : 0u);
    Reach->bDrop = bDrop;
    Reach->Drop = {DropX, DropY};
    Reach->RetreatSeconds = Retreat < 0 ? 0 : Retreat;
    Reach->Jet = Snapshot->Jet;
    if (Fuel >= 0) Reach->Jet.Fuel = static_cast<int>(Fuel * 65536);
    //A worm that thinks it has more fuel than it does plans flights it cannot finish.
    Reach->Jet.Fuel = static_cast<int>(Reach->Jet.Fuel * FuelScale);
    Reach->Ground = Nav::Reach(Reach->Map(), X, Y, Seconds, Reach->Drops);
    //Holds the two sets once they are asked for.
    lua_createtable(L, 0, 2);
    lua_setiuservalue(L, -2, 1);
    return 1;
}

int ReachGc(lua_State* L) {
    FLuaReach* Reach = static_cast<FLuaReach*>(luaL_checkudata(L, 1, ReachType));
    Drop(Reach->Snap);
    Reach->~FLuaReach();
    return 0;
}

//reach:has_air(): whether a flight could start from where the worm is.
//This does not run the flight search, and does not look at the worm's weapons yet.
int ReachHasAir(lua_State* L) {
    FLuaReach* Reach = static_cast<FLuaReach*>(luaL_checkudata(L, 1, ReachType));
    lua_pushboolean(L, Reach->Ground.Start >= 0 || Reach->Map().IsFree(Reach->X, Reach->Y));
    return 1;
}

//reach.ground and reach.air: the two sets, made when first asked for.
int ReachIndex(lua_State* L) {
    FLuaReach* Reach = static_cast<FLuaReach*>(luaL_checkudata(L, 1, ReachType));
    const char* Key = luaL_checkstring(L, 2);
    bool bGround = strcmp(Key, "ground") == 0, bAir = strcmp(Key, "air") == 0;
    if (!bGround && !bAir) {
        if (strcmp(Key, "has_air") == 0) lua_pushcfunction(L, ReachHasAir);
        else if (strcmp(Key, "parachute") == 0) lua_pushboolean(L, (Reach->Drops & Nav::EDrops::Parachute) != 0);
        else if (strcmp(Key, "drop") == 0 && Reach->bDrop) {
            //reach.drop: the flight to the drop point {x, y, frames, fuel, retreat_frames}, or nil when the worm cannot fly there.
            Reach->NeedAir();
            if (!Reach->bDropReached) {
                lua_pushnil(L);
                return 1;
            }
            lua_createtable(L, 0, 5);
            SetInt(L, "x", Reach->Drop.X);
            SetInt(L, "y", Reach->Drop.Y);
            SetInt(L, "frames", Reach->ToDrop.Frames);
            lua_pushnumber(L, Reach->ToDrop.Fuel / 65536.0);
            lua_setfield(L, -2, "fuel");
            SetInt(L, "retreat_frames", static_cast<int>(Reach->RetreatSeconds * Reach->Map().Rules.Fps));
        } else if (strcmp(Key, "drop_problem") == 0 && Reach->bDrop) {
            //reach.drop_problem: "blocked" when a worm does not fit at the drop point, "out_of_range" when fuel or time do not get it there.
            Reach->NeedAir();
            if (*Reach->DropProblem) lua_pushstring(L, Reach->DropProblem);
            else lua_pushnil(L);
        } else lua_pushnil(L);
        return 1;
    }
    lua_getiuservalue(L, 1, 1);
    if (lua_getfield(L, -1, Key) != LUA_TNIL) return 1;
    lua_pop(L, 1);
    FLuaSet* Set = static_cast<FLuaSet*>(lua_newuserdatauv(L, sizeof(FLuaSet), 1));
    Set->Reach = Reach;
    Set->bAir = bAir;
    luaL_setmetatable(L, SetType);
    //The set keeps its reach alive.
    lua_pushvalue(L, 1);
    lua_setiuservalue(L, -2, 1);
    lua_pushvalue(L, -1);
    lua_setfield(L, -3, Key);
    return 1;
}

//set:spans([area]): stretches of standing ground, {platform, area, x0, x1, y0, y1, frames}.
int SetSpansLua(lua_State* L) {
    FLuaSet* Set = CheckSet(L, 1);
    int Area = -1;
    if (lua_istable(L, 2)) {
        lua_getfield(L, 2, "id");
        Area = static_cast<int>(luaL_checkinteger(L, -1));
        lua_pop(L, 1);
    } else if (!lua_isnoneornil(L, 2)) {
        Area = static_cast<int>(luaL_checkinteger(L, 2));
    }
    std::vector<FSpan> Spans;
    SetSpans(Set, Area, Spans);
    lua_createtable(L, static_cast<int>(Spans.size()), 0);
    for (size_t I = 0; I < Spans.size(); ++I) {
        PushSpan(L, Set->Reach->Map(), Spans[I]);
        lua_rawseti(L, -2, static_cast<lua_Integer>(I + 1));
    }
    return 1;
}

//set:spots([step]): standing positions every `step` columns, {x, y, platform, area, frames}.
int SetSpots(lua_State* L) {
    FLuaSet* Set = CheckSet(L, 1);
    int Step = std::max(1, static_cast<int>(luaL_optinteger(L, 2, DefaultSpotStep)));
    std::vector<FSpan> Spans;
    SetSpans(Set, -1, Spans);
    lua_newtable(L);
    int N = 0;
    for (const FSpan& Span : Spans) {
        for (int X = Span.X0; X <= Span.X1; X += Step) {
            PushSpot(L, Set->Reach->Map(), Span.Platform, X, Set->Reach->Frames(Set->bAir, Span.Platform, X));
            lua_rawseti(L, -2, ++N);
        }
    }
    return 1;
}

//set:areas(): the areas the set reaches into.
//Ground: {id, need, frames, length, closed}; air: {id, fuel, frames, length, closed, direct, landing}.
int SetAreas(lua_State* L) {
    FLuaSet* Set = CheckSet(L, 1);
    FLuaReach* Reach = Set->Reach;
    const Nav::FMap& Map = Reach->Map();
    if (Set->bAir) Reach->NeedAir();
    struct FTotal { int Length = 0, Frames = -1, Need = 255; };
    std::vector<FTotal> Totals(Map.Areas.size());
    std::vector<FSpan> Spans;
    SetSpans(Set, -1, Spans);
    for (const FSpan& Span : Spans) {
        FTotal& T = Totals[Map.Platforms[Span.Platform].Area];
        T.Length += Span.X1 - Span.X0 + 1;
        if (T.Frames < 0 || Span.Frames < T.Frames) T.Frames = Span.Frames;
        if (!Set->bAir) T.Need = std::min<int>(T.Need, Reach->Ground.Need[Span.Platform]);
    }
    lua_newtable(L);
    int N = 0;
    auto Begin = [&](int Area) {
        lua_createtable(L, 0, 8);
        SetInt(L, "id", Area);
        SetInt(L, "frames", Totals[Area].Frames);
        SetInt(L, "length", Totals[Area].Length);
        SetBool(L, "closed", Map.Areas[Area].Closed());
        //Lets nav.visible take the area as a target.
        lua_pushvalue(L, 1);
        lua_setfield(L, -2, "set");
    };
    if (!Set->bAir) {
        for (int Area = 0; Area < static_cast<int>(Totals.size()); ++Area) {
            if (!Totals[Area].Length) continue;
            Begin(Area);
            lua_pushstring(L, NeedName(Totals[Area].Need));
            lua_setfield(L, -2, "need");
            lua_rawseti(L, -2, ++N);
        }
        return 1;
    }
    //Cheapest flight first, as the search lists them.
    for (const Nav::FAreaAccess& A : Reach->Access.Air) {
        if (A.Area < 0 || A.Area >= static_cast<int>(Totals.size()) || !Totals[A.Area].Length) continue;
        Begin(A.Area);
        lua_pushnumber(L, A.Fuel / 65536.0);
        lua_setfield(L, -2, "fuel");
        SetBool(L, "direct", A.bDirect);
        PushPoint(L, A.Land.X, A.Land.Y);
        lua_setfield(L, -2, "landing");
        lua_rawseti(L, -2, ++N);
        Totals[A.Area].Length = 0;
    }
    //Ground past a landing that the search lists under no area of its own.
    for (int Area = 0; Area < static_cast<int>(Totals.size()); ++Area) {
        if (!Totals[Area].Length) continue;
        Begin(Area);
        SetBool(L, "direct", false);
        lua_rawseti(L, -2, ++N);
    }
    return 1;
}

//Finds the standing position a script means; false when the point is over no ground or the ground is not in the set.
bool Locate(lua_State* L, FLuaSet* Set, int Index, int* Platform, int* X, int* Frames) {
    int Y = 0;
    luaL_argcheck(L, ToPosition(L, Index, X, &Y), Index, "a worm or a position {x=, y=} is expected");
    if (!SnapToGround(Set->Reach->Map(), *X, Y, Platform)) return false;
    *Frames = Set->Reach->Frames(Set->bAir, *Platform, *X);
    return *Frames >= 0;
}

//set:contains(pos): whether the worm can stand there in time.
int SetContains(lua_State* L) {
    int Platform = -1, X = 0, Frames = -1;
    lua_pushboolean(L, Locate(L, CheckSet(L, 1), 2, &Platform, &X, &Frames));
    return 1;
}

//set:frames_at(pos): the earliest arrival there, or nil.
int SetFramesAt(lua_State* L) {
    int Platform = -1, X = 0, Frames = -1;
    if (Locate(L, CheckSet(L, 1), 2, &Platform, &X, &Frames)) lua_pushinteger(L, Frames);
    else lua_pushnil(L);
    return 1;
}

//set:nearest(pos): the standing position of the set closest to a point, or nil when the set is empty.
int SetNearest(lua_State* L) {
    FLuaSet* Set = CheckSet(L, 1);
    int X = 0, Y = 0;
    luaL_argcheck(L, ToPosition(L, 2, &X, &Y), 2, "a worm or a position {x=, y=} is expected");
    const Nav::FMap& Map = Set->Reach->Map();
    std::vector<FSpan> Spans;
    SetSpans(Set, -1, Spans);
    long long Best = -1;
    int BestPlatform = -1, BestX = 0;
    for (const FSpan& Span : Spans) {
        const Nav::FPlatform& P = Map.Platforms[Span.Platform];
        for (int Column = Span.X0; Column <= Span.X1; ++Column) {
            long long Dx = Column - X, Dy = Map.PlatformY(P, Column) - Y, Far = Dx * Dx + Dy * Dy;
            if (Best >= 0 && Far >= Best) continue;
            Best = Far;
            BestPlatform = Span.Platform;
            BestX = Column;
        }
    }
    if (Best < 0) lua_pushnil(L);
    else PushSpot(L, Map, BestPlatform, BestX, Set->Reach->Frames(Set->bAir, BestPlatform, BestX));
    return 1;
}

struct FMove {
    int Kind; //ELinkKind, with Walk also for walking along a platform.
    Nav::FPoint From, To;
    int Frames;
    int Over; //Pixels over the highest safe drop.
    int Dir;
};

//The moves that bring the worm to a column of a platform by `Reach`, first move first.
//`Origin` gets where the chain starts: the worm's own spot, or the landing of a flight.
bool Trace(const Nav::FMap& Map, const Nav::FReach& Reach, int Platform, int X, std::vector<FMove>& Moves, Nav::FPoint* Origin) {
    if (Reach.First.size() != Map.Platforms.size() + 1) return false;
    for (int Guard = 0; Guard < MaxRouteMoves; ++Guard) {
        const Nav::FPlatform& P = Map.Platforms[Platform];
        const Nav::FArrival* Best = nullptr;
        int BestWhen = 0;
        for (int I = Reach.First[Platform]; I < Reach.First[Platform + 1]; ++I) {
            int When = Reach.Arrivals[I].Frames + Map.WalkTime(X - Reach.Arrivals[I].X);
            if (Best && When >= BestWhen) continue;
            Best = &Reach.Arrivals[I];
            BestWhen = When;
        }
        if (!Best) return false;
        if (Best->X != X) Moves.push_back({Nav::ELinkKind::Walk, {Best->X, Map.PlatformY(P, Best->X)}, {X, Map.PlatformY(P, X)}, Map.WalkTime(X - Best->X), 0, X < Best->X ? -1 : 1});
        if (Best->Via < 0) {
            *Origin = {Best->X, Map.PlatformY(P, Best->X)};
            std::reverse(Moves.begin(), Moves.end());
            return true;
        }
        const Nav::FLink& Link = Map.Links[Best->Via];
        Moves.push_back({Link.Kind, {Link.X0, Link.Y0}, {Link.X1, Link.Y1}, Link.Frames, Map.OverSafeDrop(Link), Link.Dir});
        Platform = Link.From;
        X = Link.X0;
    }
    return false;
}

//True when one of the moves is a drop under the parachute.
bool HasChute(const std::vector<FMove>& Moves) {
    for (const FMove& Move : Moves)
        if (Move.Kind == Nav::ELinkKind::Parachute) return true;
    return false;
}

//The list of moves; the list itself says has_parachute_drop.
void PushMoves(lua_State* L, const std::vector<FMove>& Moves) {
    lua_createtable(L, static_cast<int>(Moves.size()), 1);
    lua_pushboolean(L, HasChute(Moves));
    lua_setfield(L, -2, "has_parachute_drop");
    for (size_t I = 0; I < Moves.size(); ++I) {
        lua_createtable(L, 0, 5);
        lua_pushstring(L, KindName(Moves[I].Kind));
        lua_setfield(L, -2, "kind");
        PushPoint(L, Moves[I].From.X, Moves[I].From.Y);
        lua_setfield(L, -2, "from");
        PushPoint(L, Moves[I].To.X, Moves[I].To.Y);
        lua_setfield(L, -2, "to");
        SetInt(L, "frames", Moves[I].Frames);
        if (Moves[I].Over > 0) SetInt(L, "over", Moves[I].Over);
        lua_rawseti(L, -2, static_cast<lua_Integer>(I + 1));
    }
}

//set:route(pos): how to get there, or nil.
//Ground: a list of moves {kind, from, to, frames}, with has_parachute_drop.
//Air: {flight = {points, fuel, frames, landing}, after = moves on the ground from the landing, has_parachute_drop}.
int SetRoute(lua_State* L) {
    FLuaSet* Set = CheckSet(L, 1);
    FLuaReach* Reach = Set->Reach;
    const Nav::FMap& Map = Reach->Map();
    int Platform = -1, X = 0, Frames = -1;
    if (!Locate(L, Set, 2, &Platform, &X, &Frames)) {
        lua_pushnil(L);
        return 1;
    }
    std::vector<FMove> Moves;
    Nav::FPoint Origin = {0, 0};
    if (Set->bAir) Reach->NeedAir();
    if (!Trace(Map, Set->bAir ? Reach->Access.AirReach : Reach->Ground, Platform, X, Moves, &Origin)) {
        lua_pushnil(L);
        return 1;
    }
    if (!Set->bAir) {
        PushMoves(L, Moves);
        return 1;
    }
    Nav::FFlightPlan Plan;
    if (!Reach->PlanFlight(Origin, &Plan)) {
        lua_pushnil(L);
        return 1;
    }
    lua_createtable(L, 0, 3);
    lua_createtable(L, 0, 4);
    lua_createtable(L, static_cast<int>(Plan.Path.size()), 0);
    for (size_t I = 0; I < Plan.Path.size(); ++I) {
        //The path is in half pixels.
        lua_createtable(L, 0, 2);
        lua_pushnumber(L, Plan.Path[I].X / 2.0);
        lua_setfield(L, -2, "x");
        lua_pushnumber(L, Plan.Path[I].Y / 2.0);
        lua_setfield(L, -2, "y");
        lua_rawseti(L, -2, static_cast<lua_Integer>(I + 1));
    }
    lua_setfield(L, -2, "points");
    lua_pushnumber(L, Plan.Fuel / 65536.0);
    lua_setfield(L, -2, "fuel");
    SetInt(L, "frames", Plan.Frames);
    PushPoint(L, Origin.X, Origin.Y);
    lua_setfield(L, -2, "landing");
    lua_setfield(L, -2, "flight");
    PushMoves(L, Moves);
    lua_setfield(L, -2, "after");
    lua_pushboolean(L, HasChute(Moves));
    lua_setfield(L, -2, "has_parachute_drop");
    return 1;
}

void ToSteps(const std::vector<FMove>& Moves, std::vector<FStep>& Steps) {
    for (const FMove& Move : Moves) Steps.push_back({Move.Kind, Move.Dir, Move.From, Move.To, Move.Frames});
}

//set:move_to(pos, {within=, reserve_seconds=, replan=, face=, on_done=, free_jetpack=}): starts the move and returns its handle.
//A spot outside the set gives a handle that has already failed with the reason "unreachable".
int SetMoveTo(lua_State* L) {
    FLuaSet* Set = CheckSet(L, 1);
    FLuaReach* Reach = Set->Reach;
    const Nav::FMap& Map = Reach->Map();
    luaL_argcheck(L, Reach->WormId >= 0, 1, "the reach was made for a position, not a worm");
    int Platform = -1, X = 0, Frames = -1;
    if (!Locate(L, Set, 2, &Platform, &X, &Frames)) return FailedMove(L, "unreachable", 3);
    //The worm must still be in the match and have the turn.
    BYTE* Worm = WormById(Reach->WormId);
    if (!Worm || !Field<int>(Worm, Game::WormTurn)) return FailedMove(L, "turn_over", 3);
    std::vector<FMove> Moves;
    Nav::FPoint Origin = {0, 0};
    if (Set->bAir) Reach->NeedAir();
    if (!Trace(Map, Set->bAir ? Reach->Access.AirReach : Reach->Ground, Platform, X, Moves, &Origin)) return FailedMove(L, "unreachable", 3);
    FMovePlan Plan;
    Plan.Target = {X, Map.PlatformY(Map.Platforms[Platform], X)};
    ToSteps(Moves, Plan.Steps);
    if (Set->bAir) {
        Nav::FFlightPlan Flight;
        if (!Reach->PlanFlight(Origin, &Flight) || Flight.Path.size() < 3) return FailedMove(L, "unreachable", 3);
        Plan.bFlight = true;
        if (Reach->bDrop) {
            Plan.bDrop = true;
            Plan.DropX = Reach->Drop.X + 0.5f;
            Plan.DropY = Reach->Drop.Y + 0.5f;
        }
        Plan.Landing = Origin;
        Plan.FlightFrames = Flight.Frames;
        Plan.FlightFuel = Flight.Fuel;
        //From the take-off point on: the first point is where the worm stands.
        //Points are in half pixels, the middle of a pixel is half a pixel on.
        for (size_t I = 1; I < Flight.Path.size(); ++I) {
            Plan.Flight.push_back(Flight.Path[I].X / 2.0f + 0.5f);
            Plan.Flight.push_back(Flight.Path[I].Y / 2.0f + 0.5f);
        }
    }
    return StartMove(L, Worm, Plan, Reach->Drops, 3);
}

//nav.stand(pos): the standing position at or near a point in its column, or nil.
int NavStand(lua_State* L) {
    int X = 0, Y = 0, Platform = -1;
    luaL_argcheck(L, ToPosition(L, 1, &X, &Y), 1, "a worm or a position {x=, y=} is expected");
    FSnapshot* Snapshot = TakeSnapshot(L);
    FHold Hold(Snapshot);
    if (SnapToGround(*Snapshot->Map, X, Y, &Platform)) PushSpot(L, *Snapshot->Map, Platform, X, -1);
    else lua_pushnil(L);
    return 1;
}

//nav.spot(pos): facts about the standing position at a point, or nil.
//{x, y, platform, area, wet, hazard, closed, headroom, open_sky}.
int NavSpot(lua_State* L) {
    int X = 0, Y = 0, Platform = -1;
    luaL_argcheck(L, ToPosition(L, 1, &X, &Y), 1, "a worm or a position {x=, y=} is expected");
    FSnapshot* Snapshot = TakeSnapshot(L);
    FHold Hold(Snapshot);
    const Nav::FMap& Map = *Snapshot->Map;
    if (!SnapToGround(Map, X, Y, &Platform)) {
        lua_pushnil(L);
    } else {
        const Nav::FPlatform& P = Map.Platforms[Platform];
        PushSpot(L, Map, Platform, X, -1);
        SetBool(L, "wet", P.bWet);
        SetBool(L, "hazard", (Map.Cell(X, Y) & Nav::ECell::Hazard) != 0);
        SetBool(L, "closed", Map.Areas[P.Area].Closed());
        int Edge = Map.EdgeAt(Platform, X);
        if (Edge >= 0) {
            SetInt(L, "headroom", Map.Edges[Edge].Headroom);
            lua_pushnumber(L, Map.Edges[Edge].Sky / 100.0);
            lua_setfield(L, -2, "open_sky");
        }
    }
    return 1;
}

//nav.over_safe_drop(move): pixels a drop is over the highest one that does not hurt, 0 for any other move.
int NavOverSafeDrop(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    if (lua_getfield(L, 1, "over") != LUA_TNUMBER) lua_pushinteger(L, 0);
    return 1;
}

//nav.sees(from, to): true when no land lies on the straight line between two positions.
int NavSees(lua_State* L) {
    int X0 = 0, Y0 = 0, X1 = 0, Y1 = 0;
    luaL_argcheck(L, ToPosition(L, 1, &X0, &Y0), 1, "a worm or a position {x=, y=} is expected");
    luaL_argcheck(L, ToPosition(L, 2, &X1, &Y1), 2, "a worm or a position {x=, y=} is expected");
    FSnapshot* Snapshot = TakeSnapshot(L);
    FHold Hold(Snapshot);
    lua_pushboolean(L, Nav::Sees(*Snapshot->Map, Snapshot->Air, {X0, Y0}, {X1, Y1}));
    return 1;
}

struct FSeenSpan {
    int Platform, X0, X1, Y0, Y1, Area;
    int Frames;
    unsigned long long By; //Bit per eye that sees it.
};

struct FLuaSeen {
    std::vector<FSeenSpan> Spans;
    int Columns = 0, Seen = 0;
};

//Collects the stretches a target names: a reach (its ground set), a set, an area, a span, a spot, or a list of those.
void Targets(lua_State* L, int Index, const Nav::FMap& Map, std::vector<FSpan>& Out, int Depth = 0) {
    Index = lua_absindex(L, Index);
    if (FLuaReach* Reach = static_cast<FLuaReach*>(luaL_testudata(L, Index, ReachType))) {
        FLuaSet Ground = {Reach, false};
        SetSpans(&Ground, -1, Out);
        return;
    }
    if (FLuaSet* Set = static_cast<FLuaSet*>(luaL_testudata(L, Index, SetType))) {
        SetSpans(Set, -1, Out);
        return;
    }
    int X = 0, Y = 0, Platform = -1;
    if (lua_isuserdata(L, Index)) {
        //A worm: the ground it stands on.
        luaL_argcheck(L, ToPosition(L, Index, &X, &Y), 1, "a reach, a set, an area, a span, a spot or a list of those is expected");
        if (SnapToGround(Map, X, Y, &Platform)) Out.push_back({Platform, X, X, -1});
        return;
    }
    luaL_argcheck(L, lua_istable(L, Index) && Depth < 4, 1, "a reach, a set, an area, a span, a spot or a list of those is expected");
    if (lua_getfield(L, Index, "x0") == LUA_TNUMBER) {
        FSpan Span = {-1, static_cast<int>(lua_tointeger(L, -1)), 0, -1};
        lua_getfield(L, Index, "x1");
        Span.X1 = static_cast<int>(luaL_checkinteger(L, -1));
        lua_getfield(L, Index, "platform");
        Span.Platform = static_cast<int>(luaL_checkinteger(L, -1));
        if (lua_getfield(L, Index, "frames") == LUA_TNUMBER) Span.Frames = static_cast<int>(lua_tointeger(L, -1));
        lua_pop(L, 4);
        luaL_argcheck(L, Span.Platform >= 0 && Span.Platform < static_cast<int>(Map.Platforms.size()), 1, "the span names no platform of this level");
        const Nav::FPlatform& P = Map.Platforms[Span.Platform];
        Span.X0 = std::max(Span.X0, P.X0);
        Span.X1 = std::min(Span.X1, P.X0 + P.Count - 1);
        if (Span.X0 <= Span.X1) Out.push_back(Span);
        return;
    }
    lua_pop(L, 1);
    lua_getfield(L, Index, "set");
    if (FLuaSet* Set = static_cast<FLuaSet*>(luaL_testudata(L, -1, SetType))) {
        lua_getfield(L, Index, "id");
        SetSpans(Set, static_cast<int>(luaL_checkinteger(L, -1)), Out);
        lua_pop(L, 2);
        return;
    }
    lua_pop(L, 1);
    if (ToPosition(L, Index, &X, &Y)) {
        if (SnapToGround(Map, X, Y, &Platform)) Out.push_back({Platform, X, X, -1});
        return;
    }
    for (lua_Integer I = 1; lua_rawgeti(L, Index, I) != LUA_TNIL; ++I) {
        Targets(L, -1, Map, Out, Depth + 1);
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
}

//nav.visible(target, eyes, {step=, by=}): what the eyes see of the target.
int NavVisible(lua_State* L) {
    int Step = DefaultSightStep;
    bool bBy = false;
    if (lua_istable(L, 3)) {
        if (lua_getfield(L, 3, "step") == LUA_TNUMBER) Step = std::max(1, static_cast<int>(lua_tointeger(L, -1)));
        lua_getfield(L, 3, "by");
        bBy = lua_toboolean(L, -1) != 0;
        lua_pop(L, 2);
    }
    //The eyes: one worm, or a list of worms.
    luaL_argcheck(L, lua_istable(L, 2) || lua_isuserdata(L, 2), 2, "a worm or a list of worms is expected");
    std::vector<Nav::FPoint> Eyes;
    lua_newtable(L);
    const int EyeList = lua_gettop(L);
    int Ex = 0, Ey = 0;
    if (ToPosition(L, 2, &Ex, &Ey)) {
        Eyes.push_back({Ex, Ey});
        lua_pushvalue(L, 2);
        lua_rawseti(L, EyeList, 1);
    } else {
        for (lua_Integer I = 1; lua_rawgeti(L, 2, I) != LUA_TNIL && Eyes.size() < 64; ++I) {
            luaL_argcheck(L, ToPosition(L, -1, &Ex, &Ey), 2, "a worm or a list of worms is expected");
            Eyes.push_back({Ex, Ey});
            lua_rawseti(L, EyeList, static_cast<lua_Integer>(Eyes.size()));
        }
        lua_settop(L, EyeList);
    }

    FSnapshot* Snapshot = TakeSnapshot(L);
    FHold Hold(Snapshot);
    const Nav::FMap& Map = *Snapshot->Map;
    std::vector<FSpan> Wanted;
    FLuaSeen* Seen = new (lua_newuserdatauv(L, sizeof(FLuaSeen), 1)) FLuaSeen;
    luaL_setmetatable(L, SeenType);
    lua_pushvalue(L, EyeList);
    lua_setiuservalue(L, -2, 1);
    //A snapshot taken by a reach stays alive through that reach, so the stretches read from it match this one's platforms only while the land is unchanged.
    Targets(L, 1, Map, Wanted);
    auto Look = [&](int X, int Y) {
        unsigned long long By = 0;
        for (size_t E = 0; E < Eyes.size(); ++E) {
            if (!Nav::Sees(Map, Snapshot->Air, Eyes[E], {X, Y})) continue;
            By |= 1ull << E;
            if (!bBy) break;
        }
        return By;
    };
    for (const FSpan& Span : Wanted) {
        const Nav::FPlatform& P = Map.Platforms[Span.Platform];
        auto Add = [&](int X0, int X1, unsigned long long By) {
            Seen->Columns += X1 - X0 + 1;
            if (By) Seen->Seen += X1 - X0 + 1;
            if (!Seen->Spans.empty() && Seen->Spans.back().Platform == Span.Platform && Seen->Spans.back().X1 + 1 == X0 && Seen->Spans.back().By == By && X0 != Span.X0) {
                Seen->Spans.back().X1 = X1;
                Seen->Spans.back().Y1 = Map.PlatformY(P, X1);
            } else {
                Seen->Spans.push_back({Span.Platform, X0, X1, Map.PlatformY(P, X0), Map.PlatformY(P, X1), P.Area, Span.Frames, By});
            }
        };
        //Each tested column speaks for the columns up to the next one; the last column is tested for itself.
        for (int X = Span.X0; X < Span.X1; X += Step) Add(X, std::min(X + Step, Span.X1) - 1, Look(X, Map.PlatformY(P, X)));
        Add(Span.X1, Span.X1, Look(Span.X1, Map.PlatformY(P, Span.X1)));
    }
    return 1;
}

int SeenGc(lua_State* L) {
    static_cast<FLuaSeen*>(luaL_checkudata(L, 1, SeenType))->~FLuaSeen();
    return 0;
}

//Pushes the spans of one kind: 0 all, 1 seen, 2 hidden.
int SeenList(lua_State* L, int Which) {
    FLuaSeen* Seen = static_cast<FLuaSeen*>(luaL_checkudata(L, 1, SeenType));
    lua_getiuservalue(L, 1, 1);
    const int EyeList = lua_gettop(L);
    lua_newtable(L);
    int N = 0;
    for (const FSeenSpan& Span : Seen->Spans) {
        if ((Which == 1 && !Span.By) || (Which == 2 && Span.By)) continue;
        lua_createtable(L, 0, 9);
        SetInt(L, "platform", Span.Platform);
        SetInt(L, "area", Span.Area);
        SetInt(L, "x0", Span.X0);
        SetInt(L, "x1", Span.X1);
        SetInt(L, "y0", Span.Y0);
        SetInt(L, "y1", Span.Y1);
        if (Span.Frames >= 0) SetInt(L, "frames", Span.Frames);
        SetBool(L, "seen", Span.By != 0);
        lua_newtable(L);
        int Count = 0;
        for (int E = 0; E < 64; ++E) {
            if (!((Span.By >> E) & 1)) continue;
            lua_rawgeti(L, EyeList, E + 1);
            lua_rawseti(L, -2, ++Count);
        }
        lua_setfield(L, -2, "by");
        lua_rawseti(L, -2, ++N);
    }
    return 1;
}

//seen:spans(): every stretch, {platform, area, x0, x1, y0, y1, frames, seen, by}.
//`by` lists the eyes that see it: all of them with the option by = true, otherwise only the first one found.
int SeenSpans(lua_State* L) { return SeenList(L, 0); }
int SeenExposed(lua_State* L) { return SeenList(L, 1); }
int SeenHidden(lua_State* L) { return SeenList(L, 2); }

//seen:fraction(): the share of the target's columns in view, 0 to 1.
int SeenFraction(lua_State* L) {
    FLuaSeen* Seen = static_cast<FLuaSeen*>(luaL_checkudata(L, 1, SeenType));
    lua_pushnumber(L, Seen->Columns ? static_cast<double>(Seen->Seen) / Seen->Columns : 0.0);
    return 1;
}

//seen:at(pos): true or false for a position of the target, nil when it is not part of the target.
int SeenAt(lua_State* L) {
    FLuaSeen* Seen = static_cast<FLuaSeen*>(luaL_checkudata(L, 1, SeenType));
    int X = 0, Y = 0;
    luaL_argcheck(L, ToPosition(L, 2, &X, &Y), 2, "a worm or a position {x=, y=} is expected");
    const FSeenSpan* Best = nullptr;
    for (const FSeenSpan& Span : Seen->Spans) {
        if (X < Span.X0 || X > Span.X1) continue;
        //Several platforms can share a column: the one nearest in height is meant.
        if (!Best || abs((Span.Y0 + Span.Y1) / 2 - Y) < abs((Best->Y0 + Best->Y1) / 2 - Y)) Best = &Span;
    }
    if (Best) lua_pushboolean(L, Best->By != 0);
    else lua_pushnil(L);
    return 1;
}
}

int PlanGround(int X, int Y, int ToX, int ToY, unsigned Drops, FMovePlan* Plan, const Nav::FBans* Bans) {
    if (!FindNav() || Request() != 1) return 1;
    const char* Why = "";
    FSnapshot* Snapshot = TrySnapshot(&Why);
    if (!Snapshot) return 1;
    FHold Hold(Snapshot);
    const Nav::FMap& Map = *Snapshot->Map;
    int Platform = -1;
    if (!SnapToGround(Map, ToX, ToY, &Platform)) return 2;
    double Seconds = TurnSecondsLeft();
    Nav::FReach Reach = Nav::Reach(Map, X, Y, Seconds <= 0 ? -1 : Seconds, Drops, Bans);
    std::vector<FMove> Moves;
    Nav::FPoint Origin = {0, 0};
    if (FLuaReach::FramesIn(Reach, Map, Platform, ToX) < 0 || !Trace(Map, Reach, Platform, ToX, Moves, &Origin)) return 2;
    *Plan = FMovePlan();
    Plan->Target = {ToX, ToY};
    ToSteps(Moves, Plan->Steps);
    return 0;
}

const int WormHalfW = 5, WormHalfH = 8; //A worm's box for shots, about its collision mask.

//The option fast of a solver call: true for the few-flights solve, "guess" for the one-flight guess.
Shot::ESolve SolveMode(lua_State* L, int Options) {
    Shot::ESolve Mode = Shot::ESolve::Full;
    if (lua_istable(L, Options)) {
        const int Type = lua_getfield(L, Options, "fast");
        if (Type == LUA_TSTRING && strcmp(lua_tostring(L, -1), "guess") == 0) Mode = Shot::ESolve::Guess;
        else if (lua_toboolean(L, -1)) Mode = Shot::ESolve::Fast;
        lua_pop(L, 1);
    }
    return Mode;
}

//Shot::FLand for a snapshot's map, with the memo of what touches its land.
//The boxes of what wa.<Table>.all() lists (crates, mines, worms): the mask's box when the entity can be read, else a box of the given half size.
//The worm with the turn is left out: it is the one shooting.
void AddLoose(lua_State* L, const char* Table, int HalfW, int HalfH, std::vector<Nav::FSolidBox>& Out, const FSnapshot* Stamped = nullptr) {
    const int Top = lua_gettop(L);
    lua_getglobal(L, "wa");
    if (lua_istable(L, -1) && lua_getfield(L, -1, Table) == LUA_TTABLE && lua_getfield(L, -1, "all") == LUA_TFUNCTION && lua_pcall(L, 0, 1, 0) == LUA_OK && lua_istable(L, -1)) {
        const int List = lua_gettop(L);
        for (int I = 1; lua_geti(L, List, I) != LUA_TNIL; ++I) {
            int X = 0, Y = 0;
            lua_getfield(L, -1, "turn");
            const bool bShooter = lua_toboolean(L, -1) != 0;
            lua_pop(L, 1);
            if (!bShooter && ToPosition(L, -1, &X, &Y)) {
                //A worm stamped into the land where it stands is there with its true mask already.
                bool bInLand = false;
                for (int O = 0; Stamped && O < Stamped->ObstacleCount && !bInLand; ++O) {
                    const FWkNavObstacle& Obstacle = Stamped->Obstacles[O];
                    bInLand = Obstacle.Kind == WkNavKindWorm && Obstacle.X == X && Obstacle.Y == Y;
                }
                if (bInLand) {
                    lua_pop(L, 1);
                    continue;
                }
                Nav::FSolidBox Box = {X - HalfW, Y - HalfH, X + HalfW, Y + HalfH};
                if (Stamped) {
                    //One that is not gets the box of the worm mask, which the entity's own shape is wider than.
                    Box = {X, Y, X, Y};
                    for (const Nav::FBodyRow& Row : Stamped->Map->Body.Rows) {
                        Box.Left = std::min(Box.Left, X + Row.Left);
                        Box.Right = std::max(Box.Right, X + Row.Right);
                        Box.Top = std::min(Box.Top, Y + Row.Dy);
                        Box.Bottom = std::max(Box.Bottom, Y + Row.Dy);
                    }
                    static int Logged = 0;
                    if (Logged < 6 && ++Logged) Logf("shot land: worm not in the land at %d,%d, box %d,%d to %d,%d", X, Y, Box.Left, Box.Top, Box.Right, Box.Bottom);
                    Out.push_back(Box);
                    lua_pop(L, 1);
                    continue;
                }
                lua_getfield(L, -1, "id");
                BYTE* Entity = reinterpret_cast<BYTE*>(static_cast<uintptr_t>(static_cast<long long>(lua_tonumber(L, -1))));
                lua_pop(L, 1);
                if (Entity && !IsBadReadPtr(Entity, 0xE0)) {
                    BYTE* Shape = Field<BYTE*>(Entity, 0xDC);
                    if (Shape && !IsBadReadPtr(Shape, 0x20)) {
                        const int W = Field<int>(Shape, 0xC), H = Field<int>(Shape, 0x10), Cx = Field<int>(Shape, 0x14), Cy = Field<int>(Shape, 0x18);
                        if (W > 0 && H > 0 && W <= 64 && H <= 64 && Cx >= 0 && Cy >= 0 && Cx <= W && Cy <= H) Box = {X - Cx, Y - Cy, X - Cx + W - 1, Y - Cy + H - 1};
                    }
                }
                static int Logged = 0;
                if (Logged < 6 && ++Logged) Logf("shot land: %s at %d,%d, box %d,%d to %d,%d", Table, X, Y, Box.Left, Box.Top, Box.Right, Box.Bottom);
                Out.push_back(Box);
            }
            lua_pop(L, 1);
        }
    }
    lua_settop(L, Top);
}

Shot::FLand LandOf(lua_State* L, FSnapshot* Snapshot) {
    static std::vector<uint8_t> Memo;
    static std::vector<Nav::FSolidBox> Loose, NotLand;
    static FSnapshot* MemoOf = nullptr;
    static unsigned LooseFrame = ~0u;
    const Nav::FMap& Map = *Snapshot->Map;
    //The memo lasts as long as its map: the snapshot is held so that no later map can sit at the same address.
    if (!MemoOf || MemoOf->Map != &Map || Memo.size() != static_cast<size_t>(Map.W) * Map.H) {
        Drop(MemoOf);
        MemoOf = Snapshot;
        ++Snapshot->Users;
        Memo.assign(static_cast<size_t>(Map.W) * Map.H, 0);
    }
    if (LooseFrame != FrameNumber()) {
        LooseFrame = FrameNumber();
        Loose.clear();
        AddLoose(L, "crates", 9, 9, Loose);
        AddLoose(L, "mines", 4, 3, Loose);
        //Worms too: one whose mask overlaps the shooter's is not stamped into the land, and a shell fired through it went off on it.
        AddLoose(L, "worms", WormHalfW, WormHalfH, Loose, Snapshot);
        NotLand.clear();
        AddLoose(L, "oil", 10, 15, NotLand);
    }
    Shot::FLand Land;
    Land.Cells = Map.Cells.data() + Map.Index(0, 0);
    Land.W = Map.W;
    Land.H = Map.H;
    Land.Memo = Memo.data();
    Land.Loose = Loose.data();
    Land.LooseCount = static_cast<int>(Loose.size());
    Land.NotLand = NotLand.data();
    Land.NotLandCount = static_cast<int>(NotLand.size());
    return Land;
}

//What a shot's start needs beyond the whole pixel: the part of a pixel the position (a worm or {x=, y=}) lies past it, and the game's sine table.
void Fraction(lua_State* L, int Index, Shot::FWorld* World) {
    lua_getfield(L, Index, "x");
    lua_getfield(L, Index, "y");
    World->FracX = lua_tonumber(L, -2) - floor(lua_tonumber(L, -2));
    World->FracY = lua_tonumber(L, -1) - floor(lua_tonumber(L, -1));
    World->Sine = reinterpret_cast<const int*>(0x6A1860 + Delta);
    lua_pop(L, 2);
}

//The script's rate function and the table it is handed each time, by their places on the stack.
struct FLuaJudge {
    lua_State* L;
    int Function, Flight;
};

//Calls rate(x, y, shot); the table is the same one every time, filled in again.
double RateInLua(void* User, const Shot::FResult& R) {
    const FLuaJudge& J = *static_cast<FLuaJudge*>(User);
    lua_State* L = J.L;
    lua_pushvalue(L, J.Function);
    lua_pushnumber(L, R.X);
    lua_pushnumber(L, R.Y);
    const char* const Names[] = {"miss", "aim", "power", "frames", "bounces", "fuse", "expected_miss", "worst_miss", "closest"};
    const double Values[] = {R.Miss, R.Aim, R.Power, static_cast<double>(R.Frames), static_cast<double>(R.Bounces), static_cast<double>(R.Fuse), R.ExpectedMiss, R.WorstMiss, R.Closest};
    for (int I = 0; I < 9; ++I) {
        lua_pushnumber(L, Values[I]);
        lua_setfield(L, J.Flight, Names[I]);
    }
    lua_pushboolean(L, R.bGrazes);
    lua_setfield(L, J.Flight, "grazes");
    lua_pushvalue(L, J.Flight);
    lua_call(L, 3, 1);
    if (!lua_isnumber(L, -1)) luaL_error(L, "the rate function of ai.shot must return a number");
    const double Value = lua_tonumber(L, -1);
    lua_pop(L, 1);
    return Value;
}

//ai.shot(from, target, {weapon=, wind=, gravity=, error=, rate=}): the aim and power that send the weapon nearest to the target, or nil when none stays on the map.
int AiShot(lua_State* L) {
    int X0 = 0, Y0 = 0, X1 = 0, Y1 = 0;
    luaL_argcheck(L, ToPosition(L, 1, &X0, &Y0), 1, "a worm or a position {x=, y=} is expected");
    luaL_argcheck(L, ToPosition(L, 2, &X1, &Y1), 2, "a worm or a position {x=, y=} is expected");
    luaL_checktype(L, 3, LUA_TTABLE);
    lua_getfield(L, 3, "weapon");
    const char* const Names[] = {"bazooka", "grenade", nullptr};
    const Shot::FWeapon Weapons[] = {Shot::Bazooka, Shot::Grenade};
    const Shot::FWeapon& Weapon = Weapons[luaL_checkoption(L, -1, nullptr, Names)];
    FSnapshot* Snapshot = TakeSnapshot(L);
    FHold Hold(Snapshot);
    const Nav::FMap& Map = *Snapshot->Map;
    Shot::FWorld World;
    World.Gravity = Map.Rules.Gravity / 65536.0;
    World.WaterY = Map.Rules.WaterY;
    Fraction(L, 1, &World);
    if (lua_getfield(L, 3, "wind") == LUA_TNUMBER) World.Wind = lua_tonumber(L, -1);
    if (lua_getfield(L, 3, "gravity") == LUA_TNUMBER) World.Gravity = lua_tonumber(L, -1);
    //The same table ai.apply_aim_error takes: the shot is then picked for how it holds up under that error.
    Shot::FError Error;
    if (lua_getfield(L, 3, "error") == LUA_TTABLE) {
        const int Table = lua_gettop(L);
        if (lua_getfield(L, Table, "aim") == LUA_TNUMBER) Error.Aim = lua_tonumber(L, -1);
        if (lua_getfield(L, Table, "power") == LUA_TNUMBER) Error.Power = lua_tonumber(L, -1);
        if (lua_getfield(L, Table, "fuse") == LUA_TNUMBER) Error.Fuse = static_cast<int>(lua_tonumber(L, -1));
        lua_pop(L, 3);
    }
    //rate = function(x, y, shot): the script's own value of a shot meant to go off there, which the shot is then picked by.
    lua_settop(L, 3);
    FLuaJudge Lua = {L, 4, 5};
    Shot::FJudge Judge;
    if (lua_getfield(L, 3, "rate") == LUA_TFUNCTION) {
        Judge.Rate = RateInLua;
        Judge.User = &Lua;
    }
    lua_createtable(L, 0, 10);
    Shot::FLand Land = LandOf(L, Snapshot);
    Shot::FResult Result;
    if (!Shot::Solve(Land, World, Weapon, {X0, Y0}, {X1, Y1}, &Error, &Judge, &Result, SolveMode(L, 3))) {
        lua_pushnil(L);
        return 1;
    }
    lua_createtable(L, 0, 9);
    lua_pushnumber(L, Result.Aim);
    lua_setfield(L, -2, "aim");
    lua_pushnumber(L, Result.Power);
    lua_setfield(L, -2, "power");
    lua_pushboolean(L, Result.bGrazes);
    lua_setfield(L, -2, "grazes");
    lua_pushnumber(L, Result.Miss);
    lua_setfield(L, -2, "miss");
    SetInt(L, "facing", Result.Facing);
    SetInt(L, "frames", Result.Frames);
    SetInt(L, "x", static_cast<int>(Result.X));
    SetInt(L, "y", static_cast<int>(Result.Y));
    if (Weapon.bBounces) {
        SetInt(L, "fuse", Result.Fuse);
        SetInt(L, "bounces", Result.Bounces);
    }
    if (Result.bRough) {
        lua_pushboolean(L, 1);
        lua_setfield(L, -2, "rough");
    }
    if (Result.bRated || Result.bRough) {
        lua_pushnumber(L, Result.ExpectedMiss);
        lua_setfield(L, -2, "expected_miss");
        lua_pushnumber(L, Result.WorstMiss);
        lua_setfield(L, -2, "worst_miss");
        lua_pushnumber(L, Result.Closest);
        lua_setfield(L, -2, "closest");
    }
    if (Result.bJudged) {
        lua_pushnumber(L, Result.Value);
        lua_setfield(L, -2, "value");
    }
    return 1;
}

//nav.solid(x, y): whether the pixel is land, or part of something stamped into it (another worm, an oil drum).
int NavSolid(lua_State* L) {
    int X = static_cast<int>(luaL_checknumber(L, 1)), Y = static_cast<int>(luaL_checknumber(L, 2));
    FSnapshot* Snapshot = TakeSnapshot(L);
    FHold Hold(Snapshot);
    const Nav::FMap& Map = *Snapshot->Map;
    lua_pushboolean(L, (Map.Cell(X, Y) & Nav::ECell::Solid) != 0);
    return 1;
}

const char* ObstacleKind(int Kind) {
    return Kind == WkNavKindWorm ? "worm" : Kind == WkNavKindOilDrum ? "oil_drum" : "other";
}

//Reads the optional kind name at Index: 0 for any kind.
int WantedKind(lua_State* L, int Index) {
    if (lua_isnoneornil(L, Index)) return 0;
    const char* const Names[] = {"worm", "oil_drum", nullptr};
    return luaL_checkoption(L, Index, nullptr, Names) == 0 ? WkNavKindWorm : WkNavKindOilDrum;
}

void PushObstacle(lua_State* L, const FWkNavObstacle& O) {
    lua_createtable(L, 0, 8);
    lua_pushstring(L, ObstacleKind(O.Kind));
    lua_setfield(L, -2, "kind");
    const char* const Names[] = {"x", "y", "left", "top", "right", "bottom"};
    const int Values[] = {O.X, O.Y, O.Left, O.Top, O.Right, O.Bottom};
    for (int I = 0; I < 6; ++I) {
        lua_pushinteger(L, Values[I]);
        lua_setfield(L, -2, Names[I]);
    }
    if (O.WormId) {
        lua_pushinteger(L, O.WormId);
        lua_setfield(L, -2, "id");
    }
}

//nav.obstacles(kind): what is stamped into the land of the data, each {kind=, x=, y=, left=, top=, right=, bottom=, id= for a worm}; kind "worm" or "oil_drum" keeps only those.
int NavObstacles(lua_State* L) {
    int Kind = WantedKind(L, 1);
    FSnapshot* Snapshot = TakeSnapshot(L);
    FHold Hold(Snapshot);
    lua_newtable(L);
    int Count = 0;
    for (int I = 0; I < Snapshot->ObstacleCount; ++I) {
        if (Snapshot->Obstacles[I].Kind < 0 || (Kind && Snapshot->Obstacles[I].Kind != Kind)) continue;
        PushObstacle(L, Snapshot->Obstacles[I]);
        lua_rawseti(L, -2, ++Count);
    }
    return 1;
}

//A ledge as a table: {x, y, facing, kind = "drop"|"fall"|"water", depth, land = {x, y}, platform}.
void PushLedge(lua_State* L, const Nav::FLedge& Ledge) {
    lua_createtable(L, 0, 9);
    SetInt(L, "x", Ledge.X);
    SetInt(L, "y", Ledge.Y);
    SetInt(L, "facing", Ledge.Dir);
    lua_pushstring(L, Ledge.Kind == Nav::ELedge::Water ? "water" : Ledge.Kind == Nav::ELedge::Fall ? "fall" : "drop");
    lua_setfield(L, -2, "kind");
    SetInt(L, "depth", Ledge.Depth());
    SetInt(L, "platform", Ledge.Platform);
    lua_createtable(L, 0, 2);
    SetInt(L, "x", Ledge.LandX);
    SetInt(L, "y", Ledge.LandY);
    lua_setfield(L, -2, "land");
}

//nav.ledges(): every platform end with no ground to step onto.
int NavLedges(lua_State* L) {
    FSnapshot* Snapshot = TakeSnapshot(L);
    FHold Hold(Snapshot);
    const Nav::FMap& Map = *Snapshot->Map;
    lua_createtable(L, static_cast<int>(Map.Ledges.size()), 0);
    for (size_t I = 0; I < Map.Ledges.size(); ++I) {
        PushLedge(L, Map.Ledges[I]);
        lua_rawseti(L, -2, static_cast<lua_Integer>(I + 1));
    }
    return 1;
}

//set:ledges(): the ledges the set gets to, each with the `frames` it takes to stand there.
int SetLedges(lua_State* L) {
    FLuaSet* Set = CheckSet(L, 1);
    const Nav::FMap& Map = Set->Reach->Map();
    lua_newtable(L);
    int N = 0;
    for (const Nav::FLedge& Ledge : Map.Ledges) {
        const int Frames = Set->Reach->Frames(Set->bAir, Ledge.Platform, Ledge.X);
        if (Frames < 0) continue;
        PushLedge(L, Ledge);
        SetInt(L, "frames", Frames);
        lua_rawseti(L, -2, ++N);
    }
    return 1;
}

//nav.ledge_near(pos, [within]): the ledges that hurt or drown a worm standing there is near, one a side at most, nearest first.
//Each is a ledge with `distance` (columns to walk) and `descent` (pixels the ledge lies below the position).
int NavLedgeNear(lua_State* L) {
    int X = 0, Y = 0, Platform = -1;
    luaL_argcheck(L, ToPosition(L, 1, &X, &Y), 1, "a worm or a position {x=, y=} is expected");
    const int Within = static_cast<int>(luaL_optinteger(L, 2, 120));
    FSnapshot* Snapshot = TakeSnapshot(L);
    FHold Hold(Snapshot);
    const Nav::FMap& Map = *Snapshot->Map;
    lua_newtable(L);
    if (!SnapToGround(Map, X, Y, &Platform)) return 1;
    Nav::FLedgeNear Near[2];
    int Count = 0;
    for (int Dir = -1; Dir <= 1; Dir += 2)
        if (Map.NearLedge(X, Y, Dir, Within, &Near[Count])) ++Count;
    if (Count == 2 && Near[1].Distance < Near[0].Distance) std::swap(Near[0], Near[1]);
    for (int I = 0; I < Count; ++I) {
        PushLedge(L, Map.Ledges[Near[I].Ledge]);
        SetInt(L, "distance", Near[I].Distance);
        SetInt(L, "descent", Near[I].Descent);
        lua_rawseti(L, -2, I + 1);
    }
    return 1;
}

//nav.obstacle_near(pos, kind, within): the nearest obstacle of that kind and its distance in pixels, measured to its box; nil when there is none, or none within `within`.
int NavObstacleNear(lua_State* L) {
    int X = 0, Y = 0;
    luaL_argcheck(L, ToPosition(L, 1, &X, &Y), 1, "a worm or a position {x=, y=} is expected");
    int Kind = WantedKind(L, 2);
    double Within = luaL_optnumber(L, 3, -1);
    FSnapshot* Snapshot = TakeSnapshot(L);
    FHold Hold(Snapshot);
    const FWkNavObstacle* Best = nullptr;
    double Nearest = 0;
    for (int I = 0; I < Snapshot->ObstacleCount; ++I) {
        const FWkNavObstacle& O = Snapshot->Obstacles[I];
        if (O.Kind < 0 || (Kind && O.Kind != Kind)) continue;
        double Dx = X < O.Left ? O.Left - X : X > O.Right ? X - O.Right : 0, Dy = Y < O.Top ? O.Top - Y : Y > O.Bottom ? Y - O.Bottom : 0;
        double Distance = sqrt(Dx * Dx + Dy * Dy);
        if (!Best || Distance < Nearest) Best = &O, Nearest = Distance;
    }
    if (!Best || (Within >= 0 && Nearest > Within)) {
        lua_pushnil(L);
        return 1;
    }
    PushObstacle(L, *Best);
    lua_pushnumber(L, Nearest);
    return 2;
}

//ai.shot_path(from, {weapon=, aim=, power=, facing=, wind=}): the solver's own flight of a shot, a list of {x=, y=} per frame, for checking it against the game.
int AiShotPath(lua_State* L) {
    int X = 0, Y = 0;
    luaL_argcheck(L, ToPosition(L, 1, &X, &Y), 1, "a worm or a position {x=, y=} is expected");
    luaL_checktype(L, 2, LUA_TTABLE);
    lua_getfield(L, 2, "weapon");
    const char* const Names[] = {"bazooka", "grenade", nullptr};
    const Shot::FWeapon Weapons[] = {Shot::Bazooka, Shot::Grenade};
    const Shot::FWeapon& Weapon = Weapons[luaL_checkoption(L, -1, nullptr, Names)];
    lua_getfield(L, 2, "aim");
    lua_getfield(L, 2, "power");
    lua_getfield(L, 2, "facing");
    lua_getfield(L, 2, "wind");
    double Aim = luaL_checknumber(L, -4), Power = luaL_checknumber(L, -3);
    int Facing = luaL_checknumber(L, -2) < 0 ? -1 : 1;
    FSnapshot* Snapshot = TakeSnapshot(L);
    FHold Hold(Snapshot);
    const Nav::FMap& Map = *Snapshot->Map;
    Shot::FWorld World;
    World.Gravity = Map.Rules.Gravity / 65536.0;
    World.WaterY = Map.Rules.WaterY;
    World.Wind = lua_tonumber(L, -1);
    lua_pop(L, 5);
    Fraction(L, 1, &World);
    std::vector<double> Points;
    Shot::Path(LandOf(L, Snapshot), World, Weapon, {X, Y}, Aim, Power, Facing, &Points);
    lua_createtable(L, static_cast<int>(Points.size() / 2), 0);
    for (size_t I = 0; I + 1 < Points.size(); I += 2) {
        lua_createtable(L, 0, 2);
        lua_pushnumber(L, Points[I]);
        lua_setfield(L, -2, "x");
        lua_pushnumber(L, Points[I + 1]);
        lua_setfield(L, -2, "y");
        lua_rawseti(L, -2, static_cast<lua_Integer>(I / 2 + 1));
    }
    return 1;
}

//ai.drop(from, {weapon = "dynamite"|"mine", facing=, path=}): where a weapon let go by a worm standing there ends up; the worm's aim does not matter.
//{x, y, frames, rests, lost, bounces, path = {{x=, y=}, ...}}: `lost` when it goes into the water or off the map, `rests` when it lies still by the end.
int AiDrop(lua_State* L) {
    int X = 0, Y = 0;
    luaL_argcheck(L, ToPosition(L, 1, &X, &Y), 1, "a worm or a position {x=, y=} is expected");
    luaL_checktype(L, 2, LUA_TTABLE);
    lua_getfield(L, 2, "weapon");
    const char* const Names[] = {"dynamite", "mine", nullptr};
    const Shot::FDropped Weapons[] = {Shot::Dynamite, Shot::Mine};
    const Shot::FDropped& Weapon = Weapons[luaL_checkoption(L, -1, "dynamite", Names)];
    lua_getfield(L, 2, "facing");
    lua_getfield(L, 2, "path");
    const int Facing = luaL_checknumber(L, -2) < 0 ? -1 : 1;
    const bool bPath = lua_toboolean(L, -1) != 0;
    lua_pop(L, 3);
    FSnapshot* Snapshot = TakeSnapshot(L);
    FHold Hold(Snapshot);
    const Nav::FMap& Map = *Snapshot->Map;
    Shot::FWorld World;
    World.Gravity = Map.Rules.Gravity / 65536.0;
    World.WaterY = Map.Rules.WaterY;
    Fraction(L, 1, &World);
    std::vector<double> Points;
    const Shot::FDrop Drop = Shot::Drop(LandOf(L, Snapshot), World, Weapon, {X, Y}, Facing, bPath ? &Points : nullptr);
    lua_createtable(L, 0, 7);
    lua_pushnumber(L, Drop.X);
    lua_setfield(L, -2, "x");
    lua_pushnumber(L, Drop.Y);
    lua_setfield(L, -2, "y");
    SetInt(L, "frames", Drop.Frames);
    SetInt(L, "bounces", Drop.Bounces);
    SetBool(L, "rests", Drop.bResting);
    SetBool(L, "lost", Drop.bLost);
    if (bPath) {
        lua_createtable(L, static_cast<int>(Points.size() / 2), 0);
        for (size_t I = 0; I + 1 < Points.size(); I += 2) {
            lua_createtable(L, 0, 2);
            lua_pushnumber(L, Points[I]);
            lua_setfield(L, -2, "x");
            lua_pushnumber(L, Points[I + 1]);
            lua_setfield(L, -2, "y");
            lua_rawseti(L, -2, static_cast<lua_Integer>(I / 2 + 1));
        }
        lua_setfield(L, -2, "path");
    }
    return 1;
}

//How long the blow torch (32) or the pneumatic drill (33) runs, in frames: the game starts the worm's timer from the weapon record's +0x44 (ms) and takes 20 off a frame.
int DigFrames(int Id) {
    const DWORD Weapons = 0x510, Record = 0x1D0, RecordTime = 0x44;
    BYTE* World = GameWorld();
    BYTE* Table = World ? Field<BYTE*>(World, Weapons) : nullptr;
    if (!Table || IsBadReadPtr(Table + Id * Record, Record)) return 250;
    const int Ms = Field<int>(Table + Id * Record, RecordTime);
    return Ms > 0 ? (Ms + 19) / 20 : 250;
}

//ai.dig_frames("blow_torch"|"pneumatic_drill"): the frames that weapon runs in this match.
int AiDigFrames(lua_State* L) {
    const char* Name = luaL_checkstring(L, 1);
    lua_pushinteger(L, DigFrames(strcmp(Name, "pneumatic_drill") == 0 ? 33 : 32));
    return 1;
}

//ai.torch(from, {facing=, aim=, run=}): how a blow torch dig from a worm position goes, by the game's rule on a copy of the land.
//{frames, x, y, run, stop = "time"|"length"|"blocked"|"no_floor", fall, wall, cut, trail = {{x=, y=}, ...}}; nil when the game's dig shapes cannot be read.
int AiTorch(lua_State* L) {
    int X = 0, Y = 0;
    luaL_argcheck(L, ToPosition(L, 1, &X, &Y), 1, "a worm or a position {x=, y=} is expected");
    luaL_checktype(L, 2, LUA_TTABLE);
    lua_getfield(L, 2, "facing");
    lua_getfield(L, 2, "aim");
    lua_getfield(L, 2, "run");
    const int Facing = luaL_checknumber(L, -3) < 0 ? -1 : 1;
    const double Aim = luaL_optnumber(L, -2, 0.5);
    const int Run = static_cast<int>(luaL_optnumber(L, -1, 1000));
    lua_pop(L, 3);
    static Torch::FBrushes Brushes;
    static const BYTE* BrushWorld = nullptr;
    if (BrushWorld != GameWorld() || !Brushes.bRead) {
        BrushWorld = GameWorld();
        if (!Torch::ReadBrushes(BrushWorld, Brushes)) Logf("torch: the game's dig shapes are not where they are expected");
    }
    if (!Brushes.bRead) {
        lua_pushnil(L);
        return 1;
    }
    FSnapshot* Snapshot = TakeSnapshot(L);
    FHold Hold(Snapshot);
    Torch::FDig Dig;
    //The game drops the part of a pixel from the worm's position when the torch is lit.
    Torch::Dig(*Snapshot->Map, Brushes, X << 16, Y << 16, Facing, Torch::DirectionY(reinterpret_cast<const int*>(0x6A1860 + Delta), Aim), Run, DigFrames(32), Dig);
    const char* const Stops[] = {"time", "length", "blocked", "no_floor"};
    lua_createtable(L, 0, 7);
    lua_pushinteger(L, Dig.Frames);
    lua_setfield(L, -2, "frames");
    lua_pushnumber(L, Dig.X / 65536.0);
    lua_setfield(L, -2, "x");
    lua_pushnumber(L, Dig.Y / 65536.0);
    lua_setfield(L, -2, "y");
    lua_pushnumber(L, (Dig.X / 65536.0 - X) * Facing);
    lua_setfield(L, -2, "run");
    lua_pushstring(L, Stops[static_cast<int>(Dig.Stop)]);
    lua_setfield(L, -2, "stop");
    lua_pushinteger(L, Dig.Fall);
    lua_setfield(L, -2, "fall");
    //Pixels of the run that went through land the worm did not fit in, and the land pixels removed.
    lua_pushnumber(L, Dig.WallFrames * 0.54);
    lua_setfield(L, -2, "wall");
    lua_pushinteger(L, Dig.Cut);
    lua_setfield(L, -2, "cut");
    lua_createtable(L, static_cast<int>(Dig.Trail.size()), 0);
    for (size_t I = 0; I < Dig.Trail.size(); ++I) {
        lua_createtable(L, 0, 2);
        lua_pushinteger(L, Dig.Trail[I].X);
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, Dig.Trail[I].Y);
        lua_setfield(L, -2, "y");
        lua_rawseti(L, -2, static_cast<lua_Integer>(I + 1));
    }
    lua_setfield(L, -2, "trail");
    return 1;
}

//A number from -1 to 1, more often near 0, from the simulation's generator (wa.random) so every machine gets the same one.
double Spread(lua_State* L) {
    double Sum = 0;
    for (int I = 0; I < 2; ++I) {
        lua_getglobal(L, "wa");
        if (!lua_istable(L, -1) || lua_getfield(L, -1, "random") != LUA_TFUNCTION) luaL_error(L, "wa.random is missing");
        lua_pushinteger(L, -1000);
        lua_pushinteger(L, 1000);
        lua_call(L, 2, 1);
        Sum += lua_tonumber(L, -1);
        lua_pop(L, 2);
    }
    return Sum / 2000.0;
}

//Moves the field Name of the table at Out by up to the amount Options names for it, kept within Least and Most, and notes the change as <Name>_error.
void ApplyError(lua_State* L, int Out, int Options, const char* Name, const char* ErrorName, double Least, double Most, bool bWhole) {
    const double Limit = lua_getfield(L, Options, Name) == LUA_TNUMBER ? lua_tonumber(L, -1) : 0;
    const bool bHas = lua_getfield(L, Out, Name) == LUA_TNUMBER;
    const double Old = lua_tonumber(L, -1);
    lua_pop(L, 2);
    if (Limit <= 0 || !bHas) return;
    double New = Old + Spread(L) * Limit;
    if (bWhole) New = floor(New + 0.5);
    New = New < Least ? Least : New > Most ? Most : New;
    if (bWhole) lua_pushinteger(L, static_cast<lua_Integer>(New));
    else lua_pushnumber(L, New);
    lua_setfield(L, Out, Name);
    lua_pushnumber(L, New - Old);
    lua_setfield(L, Out, ErrorName);
}

//ai.apply_aim_error(shot, {aim=, power=, fuse=}): a copy of an ai.shot result with each named field off by up to that much, small errors likelier than large ones.
int AiApplyAimError(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    luaL_checktype(L, 2, LUA_TTABLE);
    lua_newtable(L);
    const int Out = lua_gettop(L);
    for (lua_pushnil(L); lua_next(L, 1);) {
        lua_pushvalue(L, -2);
        lua_insert(L, -2);
        lua_settable(L, Out);
    }
    ApplyError(L, Out, 2, "aim", "aim_error", 0.0, 1.0, false);
    ApplyError(L, Out, 2, "power", "power_error", 0.01, 1.0, false);
    ApplyError(L, Out, 2, "fuse", "fuse_error", 1.0, 5.0, true);
    return 1;
}

//The homing weapons, by the names ai.use knows them by, and their slots in the weapon table.
const char* const HomingNames[] = {"homing_missile", "homing_pigeon", "magic_bullet", nullptr};
const int HomingIds[] = {2, 4, 61};
//The weapon table (71 records of 0x1D0 bytes) and the fields of a record that say how a homing weapon flies.
const DWORD WorldWeapons = 0x510, WeaponRecord = 0x1D0, RecordPower = 0x40, RecordType = 0xA4, RecordHomingKind = 0xC4, RecordArm = 0xC8, RecordHomingTime = 0xCC;
const DWORD WorldWidth = 0x77C0, WorldLength = 0x5C4, AngleRoutine = 0x575730;

//The game's angle routine (0x575730) takes x in esi and y in edi.
int GameAngle(int X, int Y) {
    const DWORD Routine = AngleRoutine + Delta;
    int Result = 0;
    __asm {
        push esi
        push edi
        mov esi, X
        mov edi, Y
        call Routine
        mov Result, eax
        pop edi
        pop esi
    }
    return Result;
}

//How the weapon in a slot homes, read from its record; false when it is not a homing weapon.
bool ReadHoming(int Id, Shot::FHoming* Out) {
    BYTE* World = GameWorld();
    BYTE* Table = World ? Field<BYTE*>(World, WorldWeapons) : nullptr;
    if (!Table || IsBadReadPtr(Table + Id * WeaponRecord, WeaponRecord)) return false;
    BYTE* Record = Table + Id * WeaponRecord;
    if (Field<int>(Record, RecordType) != 1) return false;
    Out->ArmMs = Field<int>(Record, RecordArm);
    Out->HomeMs = Field<int>(Record, RecordHomingTime);
    Out->bDodges = Field<int>(Record, RecordHomingKind) == 2;
    Out->FixedPower = Field<int>(Record, RecordPower) / 100.0;
    return true;
}

Shot::FHoming CheckHoming(lua_State* L, int Index) {
    Shot::FHoming Weapon;
    if (!ReadHoming(HomingIds[luaL_checkoption(L, Index, nullptr, HomingNames)], &Weapon)) luaL_error(L, "the weapon's record says it is not a homing weapon");
    return Weapon;
}

Shot::FHomingWorld HomingWorld(const Nav::FMap& Map) {
    Shot::FHomingWorld Game;
    BYTE* World = GameWorld();
    if (!World) return Game;
    Game.Width = Field<int>(World, WorldWidth);
    Game.Gravity = Map.Rules.Gravity;
    Game.Length = Field<int (__stdcall*)(int*)>(World, WorldLength);
    Game.Angle = GameAngle;
    return Game;
}

//ai.homing(weapon): {arm_frames, homing_frames, avoids_land, charged, power} for "homing_missile", "homing_pigeon" or "magic_bullet".
int AiHoming(lua_State* L) {
    const Shot::FHoming Weapon = CheckHoming(L, 1);
    lua_createtable(L, 0, 5);
    SetInt(L, "arm_frames", (Weapon.ArmMs + 19) / 20);
    SetInt(L, "homing_frames", (Weapon.HomeMs + 19) / 20);
    lua_pushboolean(L, Weapon.bDodges);
    lua_setfield(L, -2, "avoids_land");
    lua_pushboolean(L, Weapon.FixedPower <= 0);
    lua_setfield(L, -2, "charged");
    lua_pushnumber(L, Weapon.FixedPower);
    lua_setfield(L, -2, "power");
    return 1;
}

//ai.homing_shot(from, target, {weapon=, marker=, rate=}): the aim (and power, for the homing missile) that makes the weapon go off nearest the target, or nil.
//The marker is where the land cursor is clicked, the target itself when left out; rate is ai.shot's.
int AiHomingShot(lua_State* L) {
    int X0 = 0, Y0 = 0, X1 = 0, Y1 = 0;
    luaL_argcheck(L, ToPosition(L, 1, &X0, &Y0), 1, "a worm or a position {x=, y=} is expected");
    luaL_argcheck(L, ToPosition(L, 2, &X1, &Y1), 2, "a worm or a position {x=, y=} is expected");
    luaL_checktype(L, 3, LUA_TTABLE);
    lua_settop(L, 3);
    lua_getfield(L, 3, "weapon");
    const Shot::FHoming Weapon = CheckHoming(L, -1);
    int MX = X1, MY = Y1;
    lua_getfield(L, 3, "marker");
    if (!lua_isnil(L, -1)) luaL_argcheck(L, ToPosition(L, -1, &MX, &MY), 3, "marker must be a worm or a position {x=, y=}");
    lua_settop(L, 3);
    FSnapshot* Snapshot = TakeSnapshot(L);
    FHold Hold(Snapshot);
    const Nav::FMap& Map = *Snapshot->Map;
    Shot::FWorld World;
    World.WaterY = Map.Rules.WaterY;
    Fraction(L, 1, &World);
    FLuaJudge Lua = {L, 4, 5};
    Shot::FJudge Judge;
    if (lua_getfield(L, 3, "rate") == LUA_TFUNCTION) {
        Judge.Rate = RateInLua;
        Judge.User = &Lua;
    }
    lua_createtable(L, 0, 10);
    Shot::FResult Result;
    if (!Shot::SolveHoming(LandOf(L, Snapshot), World, HomingWorld(Map), Weapon, {X0, Y0}, {X1, Y1}, {MX, MY}, &Judge, &Result, SolveMode(L, 3))) {
        lua_pushnil(L);
        return 1;
    }
    lua_createtable(L, 0, 11);
    lua_pushnumber(L, Result.Aim);
    lua_setfield(L, -2, "aim");
    lua_pushnumber(L, Result.Power);
    lua_setfield(L, -2, "power");
    lua_pushnumber(L, Result.Miss);
    lua_setfield(L, -2, "miss");
    SetInt(L, "facing", Result.Facing);
    SetInt(L, "frames", Result.Frames);
    SetInt(L, "x", static_cast<int>(Result.X));
    SetInt(L, "y", static_cast<int>(Result.Y));
    if (Result.bRough) {
        lua_pushboolean(L, 1);
        lua_setfield(L, -2, "rough");
    }
    lua_pushboolean(L, Result.bHomed);
    lua_setfield(L, -2, "homed");
    lua_pushboolean(L, Result.bTimedOut);
    lua_setfield(L, -2, "timed_out");
    lua_createtable(L, 0, 2);
    SetInt(L, "x", MX);
    SetInt(L, "y", MY);
    lua_setfield(L, -2, "marker");
    if (Result.bJudged) {
        lua_pushnumber(L, Result.Value);
        lua_setfield(L, -2, "value");
    }
    return 1;
}

//ai.homing_path(from, {weapon=, marker=, aim=, power=, facing=}): the model's flight, a list of {x=, y=} per frame, for checking it against the game.
int AiHomingPath(lua_State* L) {
    int X = 0, Y = 0, MX = 0, MY = 0;
    luaL_argcheck(L, ToPosition(L, 1, &X, &Y), 1, "a worm or a position {x=, y=} is expected");
    luaL_checktype(L, 2, LUA_TTABLE);
    lua_settop(L, 2);
    lua_getfield(L, 2, "weapon");
    const Shot::FHoming Weapon = CheckHoming(L, -1);
    lua_getfield(L, 2, "marker");
    luaL_argcheck(L, ToPosition(L, -1, &MX, &MY), 2, "marker must be a worm or a position {x=, y=}");
    lua_getfield(L, 2, "aim");
    lua_getfield(L, 2, "power");
    lua_getfield(L, 2, "facing");
    const double Aim = luaL_checknumber(L, -3), Power = luaL_optnumber(L, -2, 0);
    const int Facing = luaL_checknumber(L, -1) < 0 ? -1 : 1;
    lua_settop(L, 2);
    FSnapshot* Snapshot = TakeSnapshot(L);
    FHold Hold(Snapshot);
    const Nav::FMap& Map = *Snapshot->Map;
    Shot::FWorld World;
    World.WaterY = Map.Rules.WaterY;
    Fraction(L, 1, &World);
    std::vector<double> Points;
    Shot::HomingPath(LandOf(L, Snapshot), World, HomingWorld(Map), Weapon, {X, Y}, {MX, MY}, Aim, Power, Facing, &Points);
    lua_createtable(L, static_cast<int>(Points.size() / 2), 0);
    for (size_t I = 0; I + 1 < Points.size(); I += 2) {
        lua_createtable(L, 0, 2);
        lua_pushnumber(L, Points[I]);
        lua_setfield(L, -2, "x");
        lua_pushnumber(L, Points[I + 1]);
        lua_setfield(L, -2, "y");
        lua_rawseti(L, -2, static_cast<lua_Integer>(I / 2 + 1));
    }
    return 1;
}

void OpenShot(lua_State* L) {
    const luaL_Reg Functions[] = {{"shot", AiShot}, {"shot_path", AiShotPath}, {"apply_aim_error", AiApplyAimError}, {"homing", AiHoming}, {"homing_shot", AiHomingShot}, {"homing_path", AiHomingPath}, {"torch", AiTorch}, {"dig_frames", AiDigFrames}, {"drop", AiDrop}, {nullptr, nullptr}};
    luaL_setfuncs(L, Functions, 0);
}

void OpenNav(lua_State* L) {
    luaL_newmetatable(L, ReachType);
    lua_pushcfunction(L, ReachGc);
    lua_setfield(L, -2, "__gc");
    lua_pushcfunction(L, ReachIndex);
    lua_setfield(L, -2, "__index");
    lua_pop(L, 1);

    const luaL_Reg SetMethods[] = {{"areas", SetAreas}, {"spans", SetSpansLua}, {"spots", SetSpots}, {"contains", SetContains},
                                   {"frames_at", SetFramesAt}, {"nearest", SetNearest}, {"route", SetRoute}, {"move_to", SetMoveTo}, {"ledges", SetLedges}, {nullptr, nullptr}};
    luaL_newmetatable(L, SetType);
    luaL_newlib(L, SetMethods);
    lua_setfield(L, -2, "__index");
    lua_pop(L, 1);

    const luaL_Reg SeenMethods[] = {{"spans", SeenSpans}, {"exposed", SeenExposed}, {"hidden", SeenHidden}, {"fraction", SeenFraction}, {"at", SeenAt}, {nullptr, nullptr}};
    luaL_newmetatable(L, SeenType);
    lua_pushcfunction(L, SeenGc);
    lua_setfield(L, -2, "__gc");
    luaL_newlib(L, SeenMethods);
    lua_setfield(L, -2, "__index");
    lua_pop(L, 1);

    const luaL_Reg Functions[] = {{"ready", NavReady}, {"reach", NavReach}, {"stand", NavStand}, {"spot", NavSpot}, {"over_safe_drop", NavOverSafeDrop},
                                  {"sees", NavSees}, {"visible", NavVisible}, {"solid", NavSolid}, {"obstacles", NavObstacles},
                                  {"obstacle_near", NavObstacleNear}, {"ledges", NavLedges}, {"ledge_near", NavLedgeNear}, {nullptr, nullptr}};
    luaL_newlib(L, Functions);
    lua_setglobal(L, "nav");
}

bool UseMap(void (*Use)(const Nav::FMap& Map, const FWkNavObstacle* Obstacles, int Count, void* User), void* User) {
    const char* Why = "";
    FSnapshot* Snap = TrySnapshot(&Why);
    if (!Snap) return false;
    ++Snap->Users;
    Use(*Snap->Map, Snap->Obstacles, Snap->ObstacleCount, User);
    Drop(Snap);
    return true;
}
