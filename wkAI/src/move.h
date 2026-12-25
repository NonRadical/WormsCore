//Moves: a planned way to a spot and the pilot that carries it out by pressing the worm's keys.
#pragma once
#include "internal.h"

#include <vector>

#include "../../wkNav/src/nav.h"

//One move of a plan: a walk along a platform or a link.
struct FStep {
    int Kind; //Nav::ELinkKind.
    int Dir;
    Nav::FPoint From, To;
    int Frames;
};

struct FMovePlan {
    bool bFlight = false;
    std::vector<float> Flight; //The flight path from the take-off point on, x and y in pixels; the last point is the landing.
    Nav::FPoint Landing = {0, 0};
    int FlightFrames = 0, FlightFuel = 0;
    std::vector<FStep> Steps; //Ground moves, after the flight when there is one.
    Nav::FPoint Target = {0, 0};
    bool bDrop = false; //The flight passes a point where the script means to let a weapon go.
    float DropX = 0, DropY = 0;
};

//Plans ground moves from one standing position to another on the land as it is now, within the turn time left.
//0 planned, 1 the data is not ready, 2 no way there.
int PlanGround(int X, int Y, int ToX, int ToY, unsigned Drops, FMovePlan* Plan, const Nav::FBans* Bans = nullptr);

//Starts a move for the worm and pushes its handle; the options table (or nothing) is at OptionsIndex.
int StartMove(lua_State* L, BYTE* Worm, const FMovePlan& Plan, unsigned Drops, int OptionsIndex);
//Pushes a handle that has already failed.
int FailedMove(lua_State* L, const char* Reason, int OptionsIndex);
//Once a frame for the worm with the turn, from the input hook: presses the keys.
void MoveFrame(BYTE* Worm);
//Calls the on_done of a move that has ended; from a Lua call, so the callback runs where a pack's code may act.
void MoveTick(lua_State* L);
//Forgets the running move without touching Lua (a new match has its own Lua).
void MoveReset();
//Frames the worm's running move still needs, -1 when it has none.
int MoveFramesLeft(BYTE* Worm);
void OpenMove(lua_State* L);

//Adds the weapon functions to the table on top of the stack.
void OpenWeapons(lua_State* L);
void WeaponsFrame(BYTE* Worm);
void WeaponsReset();
