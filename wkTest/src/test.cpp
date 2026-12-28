//wkTest: test launcher for Worms Armageddon 3.8.1.
//Does nothing unless WA was started with "/wkargs wktest=<scenario>".
//With a scenario it walks the front end to a quick game by posting the buttons' commands (no mouse, no focus needed).
//It then edits the match setup (GameInfo) just before the match is created.
//Scenario cpu-vs-cpu: both teams are played by the computer.
//Scenario flight: no computer, the worm whose turn it is flies its jet pack along a flight planned by wkNav.dll.
//In flight "wkto=x,y" names the landing (otherwise wkNav picks one) and the outcome goes to the log as RESULT.
//Scenario ai: both teams are the computer's and nothing is flown here, for the AI packs that take the computer's place (wkAI.dll).
//Scenario players: every team is a player's, for looking at things by hand.
//Scenario mixed: the quick game as it is, a player's team against a computer team, to see that AI packs leave the player's worms alone.
//In flight "wkruns=n" does it n times in one launch: each match is ended and a new quick game started.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <share.h>

extern "C" void __cdecl WkTestBeforeMatch();
extern "C" void __cdecl WkTestWormFrame(BYTE* Worm);
extern "C" void* WkTestContinue = nullptr;
extern "C" void* WkTestWormContinue = nullptr;
extern "C" void* WkTestLoadContinue = nullptr;
extern "C" void* WkTestMapObject = nullptr; //The front end's map object, seen when WA loads a map into it.

namespace {
//Addresses are for WA.exe 3.8.1 as linked at 0x400000.
//The image is relocated at run time.
const DWORD ImageBase = 0x400000;
const DWORD CallBeforeMatch = 0x4EC63B; //A call in the front end's "run a match" routine, just ahead of the match itself.
const DWORD GameInfo = 0x87D438;        //The match setup the front end has filled in by then.
const DWORD TeamRecords = 0x450, TeamRecordSize = 0xBB8, TeamWormCount = 0xBB4, TeamName = 0x6;
//Worm names in a team record: 17 bytes each, 0x28 apart.
const DWORD TeamWormNames = 0xA77, TeamWormSize = 0x28;
const int MaxTeams = 6;
//The match runs while this field of the session object is 0.
//Setting it sends the game back to the front end screen it came from.
const DWORD SessionPointer = 0x7A0884, SessionLeave = 0x3C;
//The worm's frame routine (0x515650) calls its input routine (0x514AC0, worm in eax) here, once a frame for each worm.
const DWORD CallWormInput = 0x515D55, WormInput = 0x514AC0;
const DWORD WormState = 0x44, WormX = 0x84, WormY = 0x88, WormVX = 0x90, WormVY = 0x94, WormTurn = 0x104;
const DWORD WormKeyUp = 0x1D4, WormKeyLeft = 0x1DC, WormKeyRight = 0x1E0, WormFuel = 0x220;
const int VtableSetState = 0x38 / 4;
const int StateStanding = 0x65, StateReady = 0x67, StateJetpack = 0x78; //State 0x67 is standing with a weapon out.
//A team record's first byte is who plays it: 0 and up a player's machine, negative a computer of that strength in percent.
const int CpuPercentPerLevel = 20;

//Front end controls (dialog item ids).
const int MainLogo = 1753, MainSinglePlayer = 1000; //Main menu: its logo tells it apart from other screens using id 1000.
const int SingleQuickGame = 1347;
//With a map the match is made on the game creation screen, which plays on the map in DATA\current.thm.
const int MainCreateGame = 1002, CreateTeams = 1032, CreateMap = 1710, CreateStart = 1000;
const int TeamRowX = 40, TeamRowY = 30; //The first team row of the barracks list, in its own pixels.
const int PictureMap = 3; //A map as WA keeps a chosen one (current.thm) is a type number followed by the file: 3 for a picture, whose PNG must carry WA's "waLV" chunk and 113 palette entries at most.
const DWORD LoadMapFile = 0x44A9A0, MapType = 0x554; //WA's loader of such a file into a screen's map object, and the object's type field.
const DWORD ShowMapFile = 0x44BC50; //The routine a screen calls to take a map file (stdcall: object, path; 0 = refused): it readies the object and runs the loader, as when a network host sends its map.
const DWORD LoadMapCalls[3] = {0x44816E, 0x44B403, 0x44BCEE}; //Its calls from the front end: the first argument is the map object.

char LogPath[MAX_PATH] = "";
DWORD Delta = 0;
char Scenario[64] = "";
int CpuLevel = 3;
char MapName[128] = "";  //A map file in User\SavedLevels the match is played on, empty for the front end's own map.
int WormsPerTeam = 0; //Worms each team starts with, 0 to keep the front end's choice.
int TeamsWanted = 2; //Teams taken from the barracks on the game creation screen (wkteamcount).
int TeamsAdded = 0;
int TargetX = -1, TargetY = -1; //Flight: the landing asked for, -1 to let wkNav pick.
int Step = 0;                   //Front end progress: 0 main menu, 1 single player screen, 2 done; with a map: 10 game screen, 11 and 12 teams added, 13 started.
DWORD PressedAt = 0;
int Runs = 1, Run = 0;          //Flight: matches to fly in this launch, and how many are over.

void Logf(const char* Format, ...) {
    //The launcher reads the file while it is written: open it shared, and try again when that still fails.
    FILE* File = nullptr;
    for (int I = 0; I < 50 && !File; ++I) {
        File = _fsopen(LogPath, "a", _SH_DENYNO);
        if (!File) Sleep(2);
    }
    if (!File) return;
    va_list Args;
    va_start(Args, Format);
    vfprintf(File, Format, Args);
    va_end(Args);
    fputc('\n', File);
    fclose(File);
}

template <class T> T* At(DWORD Address) {
    return reinterpret_cast<T*>(Address + Delta);
}

//Value of "name=value" on the command line, false when absent.
bool Argument(const char* Name, char* Out, size_t Size) {
    const char* Line = GetCommandLineA();
    size_t Length = strlen(Name);
    for (const char* P = Line; (P = strstr(P, Name)) != nullptr; P += Length) {
        if (P != Line && P[-1] != ' ' && P[-1] != '"') continue;
        if (P[Length] != '=') continue;
        const char* Value = P + Length + 1;
        size_t N = strcspn(Value, " \"");
        if (N >= Size) N = Size - 1;
        memcpy(Out, Value, N);
        Out[N] = 0;
        return true;
    }
    return false;
}

//The match setup.

void ResetFlight();

//Gives a match team the name and worm names of a team in the list wkSkin makes from team folders (wkSkin\teams\WG.WGT beside WA.exe).
//The file: an 11 byte header with the team count at 5, then 2032 bytes a team starting with its name and 8 worm names, 17 bytes each.
bool TakeFolderTeam(BYTE* Team, const char* Wanted) {
    const size_t Header = 11, Record = 2032, NameSize = 17, Worms = 8;
    char Path[MAX_PATH] = "";
    GetModuleFileNameA(nullptr, Path, MAX_PATH);
    if (char* Slash = strrchr(Path, '\\')) *Slash = 0;
    strcat_s(Path, "\\wkSkin\\teams\\WG.WGT");
    FILE* File = nullptr;
    if (fopen_s(&File, Path, "rb") != 0 || !File) return false;
    BYTE Head[Header] = {}, Data[Record];
    bool bFound = false;
    if (fread(Head, 1, Header, File) == Header)
        for (int I = 0; I < Head[5] && !bFound && fread(Data, 1, Record, File) == Record; ++I) bFound = _stricmp(reinterpret_cast<char*>(Data), Wanted) == 0;
    fclose(File);
    if (!bFound) return false;
    memcpy(Team + TeamName, Data, NameSize);
    for (size_t W = 0; W < Worms; ++W) memcpy(Team + TeamWormNames + W * TeamWormSize, Data + NameSize * (1 + W), NameSize);
    return true;
}

void BeforeMatch() {
    if (!Scenario[0]) return;
    ResetFlight();
    BYTE* Info = At<BYTE>(GameInfo);
    //wkteams=A,B: the match's teams in order become these folder teams (names without spaces).
    char Wanted[256] = "";
    Argument("wkteams", Wanted, sizeof(Wanted));
    char* Next = Wanted;
    for (int I = 0; I < MaxTeams && *Next; ++I) {
        char* Comma = strchr(Next, ',');
        if (Comma) *Comma = 0;
        BYTE* Team = Info + TeamRecords + I * TeamRecordSize;
        if (*reinterpret_cast<int*>(Team + TeamWormCount) > 0) Logf("team %d: %s folder team \"%s\"", I + 1, TakeFolderTeam(Team, Next) ? "is now" : "no", Next);
        Next = Comma ? Comma + 1 : Next + strlen(Next);
    }
    int Level = CpuLevel < 1 ? 1 : CpuLevel > 5 ? 5 : CpuLevel;
    for (int I = 0; I < MaxTeams; ++I) {
        BYTE* Team = Info + TeamRecords + I * TeamRecordSize;
        if (*reinterpret_cast<int*>(Team + TeamWormCount) <= 0) continue;
        signed char Owner = static_cast<signed char>(Team[0]);
        char Name[18] = "";
        memcpy(Name, Team + TeamName, 17);
        if (WormsPerTeam > 0) {
            Logf("team %d \"%s\": %d worms -> %d", I + 1, Name, Team[TeamWormCount], WormsPerTeam);
            Team[TeamWormCount] = static_cast<BYTE>(WormsPerTeam);
        }
        if ((strcmp(Scenario, "flight") == 0 || strcmp(Scenario, "players") == 0) && Owner < 0) {
            Team[0] = 0;
            Logf("team %d \"%s\": computer -> player (nobody plays it)", I + 1, Name);
        } else if ((strcmp(Scenario, "cpu-vs-cpu") == 0 || strcmp(Scenario, "ai") == 0) && Owner >= 0) {
            Team[0] = static_cast<BYTE>(-Level * CpuPercentPerLevel);
            Logf("team %d \"%s\": player -> computer level %d", I + 1, Name, Level);
        } else {
            Logf("team %d \"%s\": owner %d kept", I + 1, Name, Owner);
        }
    }
}

//The flight scenario.

template <class T> T& Field(BYTE* Object, DWORD Offset) {
    return *reinterpret_cast<T*>(Object + Offset);
}

struct FWkNavFlight {
    int LandX, LandY, Fuel, Frames, HaveFuel, bByGround;
};
typedef int (__cdecl* FNavRequest)(void);
typedef int (__cdecl* FNavPlanFlight)(int, int, int, int, int*, int, FWkNavFlight*);
FNavRequest NavRequest = nullptr;
FNavPlanFlight NavPlan = nullptr;

//How the worm is steered: it chases a point a little ahead of itself on the planned path.
const float Ahead = 6.0f, AheadPerSpeed = 4.0f; //Pixels the chased point is ahead, and more per pixel a frame of speed.
const float Cruise = 4.0f;                      //Most pixels per frame along the path (WA caps each axis at 5).
const float SharpCornerSpeed = 0.8f;            //Speed through a sharp corner, a gentle one allows more.
const float CornerBraking = 0.1f;               //Pixels per frame per frame counted on for slowing into a corner.
const float FallSpeed = 5.5f;                   //Wanted sink on a descent: above WA's cap, so the pack stays off and the fall costs nothing.
const float FallBraking = 0.12f;                //What the up thruster is counted on to take off a fall (0.16 at best).
const float FallSide = 0.15f;                   //Sideways speed per pixel off the path while falling.
const float SlowFrom = 0.07f;                   //Speed allowed per pixel still to go, so the worm arrives slowly.
const float MinSpeed = 0.4f;
const float SideSlack = 0.15f;                  //Sideways speed error left alone.
const float GravityLead = 0.12f;                //Thrust starts this much before the worm sinks faster than wanted.
const float Arrive = 3.0f;                      //Pixels from the approach point that count as there.
const float MaxSink = 3.0f;                     //Most pixels per frame down onto the landing.
const float LineUp = 0.4f;                      //Pixels off the landing's column allowed before sinking.
const float LookAhead = 200.0f;                 //Pixels of path searched for corners to slow down for.
const float Merge = 1.5f;                       //Corners closer than this are one corner.
const int SettleFrames = 100, RestFrames = 25, MaxFrames = 4000;
const float SideBraking = 0.15f;                //Sideways speed per frame counted on for a corner (the side thruster gives 0.2).
const float FallSteep = 3.0f;                   //A leg is fallen without thrust when it goes this many times more down than across.
const float FallNear = 6.0f;                    //It must also be this close to the path, further off the worm flies back to it.
const int StuckFrames = 8, EscapeFrames = 10, MaxEscapes = 6;
const int PassWithin = 8;                       //Pixels from the planned landing that pass.

enum class EPhase { Waiting, Flying, Landing, Done };
EPhase Phase = EPhase::Waiting;
BYTE* Pilot = nullptr;
int Waited = 0, Idle = 0, Flown = 0, Rested = 0, Leg = 0;
bool bLinedUp = false;
float Path[512][2];
int PathCount = 0;
FWkNavFlight Plan = {};
int FuelAtStart = 0, FuelAtTouchdown = -1, FramesAtTouchdown = 0, FramesAtApproach = 0;
float WorstOff = 0, LastX = 0, LastY = 0, SeenX = 0, SeenY = 0;
int Still = 0, EscapeLeft = 0, Escapes = 0; //Frames without moving in flight, frames left of a way out, ways out tried.

void ResetFlight() {
    Phase = EPhase::Waiting;
    Pilot = nullptr;
    Waited = Idle = Flown = Rested = Leg = PathCount = 0;
    bLinedUp = false;
    FuelAtStart = FramesAtTouchdown = FramesAtApproach = 0;
    FuelAtTouchdown = -1;
    WorstOff = LastX = LastY = SeenX = SeenY = 0;
    Still = EscapeLeft = Escapes = 0;
}

//The flight is over: leave the match and start the next quick game when more runs are wanted.
void Finished() {
    Phase = EPhase::Done;
    if (++Run >= Runs) {
        if (Runs > 1) Logf("DONE: %d runs", Run);
        return;
    }
    BYTE* Session = *At<BYTE*>(SessionPointer);
    if (!Session) return;
    *reinterpret_cast<int*>(Session + SessionLeave) = 1;
    Step = 1;
    PressedAt = GetTickCount();
    Logf("run %d of %d over: leaving the match for the next one", Run, Runs);
}

void Result(bool bPass, const char* Why, BYTE* Worm) {
    int X = Field<int>(Worm, WormX) >> 16, Y = Field<int>(Worm, WormY) >> 16;
    //Counted to the touchdown: the wait that makes sure the worm is at rest is not part of the flight.
    int FuelLeft = FuelAtTouchdown >= 0 ? FuelAtTouchdown : Field<int>(Worm, WormFuel), Frames = FuelAtTouchdown >= 0 ? FramesAtTouchdown : Flown;
    Logf("RESULT %s: %s; worm at %d,%d, planned landing %d,%d; %d frames to touchdown, %d to the approach point (planned %d); fuel used %.2f (planned %.2f of %d); furthest from the path %.1f px",
         bPass ? "PASS" : "FAIL", Why, X, Y, Plan.LandX, Plan.LandY, Frames, FramesAtApproach, Plan.Frames, (FuelAtStart - FuelLeft) / 65536.0, Plan.Fuel / 65536.0,
         Plan.HaveFuel >> 16, WorstOff);
    Finished();
}

void SetState(BYTE* Worm, int State) {
    typedef void (__thiscall* FSetState)(BYTE*, int);
    reinterpret_cast<FSetState>(Field<void**>(Worm, 0)[VtableSetState])(Worm, State);
}

//Finds the point of the path nearest to (X, Y) from leg From on.
//Returns the distance and sets the leg and how far along it.
float NearestOnPath(float X, float Y, int From, int* AtLeg, float* Along) {
    float Best = 1e9f;
    for (int I = From; I + 1 < PathCount; ++I) {
        float DX = Path[I + 1][0] - Path[I][0], DY = Path[I + 1][1] - Path[I][1], Length2 = DX * DX + DY * DY;
        float T = Length2 > 0 ? ((X - Path[I][0]) * DX + (Y - Path[I][1]) * DY) / Length2 : 0;
        T = T < 0 ? 0 : T > 1 ? 1 : T;
        float PX = Path[I][0] + DX * T - X, PY = Path[I][1] + DY * T - Y, D = sqrtf(PX * PX + PY * PY);
        if (D < Best) {
            Best = D;
            *AtLeg = I;
            *Along = T;
        }
    }
    return Best;
}

//How fast corner I of the path may be taken: the straighter the path goes on, the faster.
//Last is the approach point.
float CornerSpeed(int I, int Last) {
    if (I >= Last) return MinSpeed;
    if (I <= 0) return Cruise;
    float AX = Path[I][0] - Path[I - 1][0], AY = Path[I][1] - Path[I - 1][1], BX = Path[I + 1][0] - Path[I][0], BY = Path[I + 1][1] - Path[I][1];
    float LengthA = sqrtf(AX * AX + AY * AY), LengthB = sqrtf(BX * BX + BY * BY), Turn = LengthA > 0 && LengthB > 0 ? (AX * BX + AY * BY) / (LengthA * LengthB) : 1;
    float Speed = Turn > 0 ? FallSpeed * Turn * Turn * Turn * Turn : 0;
    return Speed > SharpCornerSpeed ? Speed : SharpCornerSpeed;
}

//The most speed that still lets the worm slow down for every corner ahead, braking at Braking.
//ToNext is the distance to corner From + 1.
float SpeedAllowed(int From, float ToNext, int Last, float Braking) {
    float Allowed = 1e9f, Distance = ToNext;
    for (int I = From + 1; I <= Last && Distance < LookAhead; ++I) {
        float Through = CornerSpeed(I, Last), Speed = sqrtf(Through * Through + 2 * Braking * Distance);
        Allowed = Speed < Allowed ? Speed : Allowed;
        if (I < Last) {
            float DX = Path[I + 1][0] - Path[I][0], DY = Path[I + 1][1] - Path[I][1];
            Distance += sqrtf(DX * DX + DY * DY);
        }
    }
    return Allowed;
}

//How much of a wanted velocity to keep so the side thruster can still turn its sideways part into what the legs after the corners ahead need.
float SideScale(int From, float ToNext, int Last, float WantVX, float Speed) {
    float Distance = ToNext, Scale = 1;
    for (int I = From + 1; I <= Last && Distance < LookAhead; ++I) {
        float Across = 0, Length = 0;
        if (I < Last) {
            float DX = Path[I + 1][0] - Path[I][0], DY = Path[I + 1][1] - Path[I][1];
            Length = sqrtf(DX * DX + DY * DY);
            Across = Length > 0 ? DX / Length * Cruise : 0;
        }
        //The path ends at rest.
        //A leg may be flown at any speed up to the cruise.
        float Room = SideBraking * Distance / (Speed > 1 ? Speed : 1), Low = (Across < 0 ? Across : 0) - Room, High = (Across > 0 ? Across : 0) + Room;
        float Keep = WantVX > High ? High / WantVX : WantVX < Low ? Low / WantVX : 1;
        Scale = Keep < Scale ? Keep : Scale;
        Distance += Length;
    }
    return Scale;
}

void Press(BYTE* Worm, bool bUp, bool bLeft, bool bRight) {
    Field<int>(Worm, WormKeyUp) = bUp;
    Field<int>(Worm, WormKeyLeft) = bLeft;
    Field<int>(Worm, WormKeyRight) = bRight;
}

//Steers toward a wanted speed: the pack pushes up or sideways, and only gravity pulls down.
void Steer(BYTE* Worm, float WantVX, float WantVY) {
    float VX = Field<int>(Worm, WormVX) / 65536.0f, VY = Field<int>(Worm, WormVY) / 65536.0f;
    Press(Worm, VY + GravityLead > WantVY, VX > WantVX + SideSlack, VX < WantVX - SideSlack);
}

void FlightFrame(BYTE* Worm) {
    if (Phase == EPhase::Done || !Field<int>(Worm, WormTurn) || (Pilot && Pilot != Worm)) return;
    int State = Field<int>(Worm, WormState);
    float X = Field<int>(Worm, WormX) / 65536.0f, Y = Field<int>(Worm, WormY) / 65536.0f;
    if (Phase == EPhase::Waiting) {
        if (!NavRequest) {
            HMODULE Nav = GetModuleHandleA("wkNav.dll");
            NavRequest = Nav ? reinterpret_cast<FNavRequest>(GetProcAddress(Nav, "wkNav_Request")) : nullptr;
            NavPlan = Nav ? reinterpret_cast<FNavPlanFlight>(GetProcAddress(Nav, "wkNav_PlanFlight")) : nullptr;
            if (!NavRequest || !NavPlan) {
                Logf("RESULT FAIL: wkNav.dll is not loaded or too old");
                Finished();
                return;
            }
        }
        //Let the worm come to rest and the navigation data catch up with the land.
        bool bReady = NavRequest() == 1;
        static int Looked = 0;
        if (Looked++ % 250 == 0) Logf("waiting: worm state 0x%X at %d,%d, navigation data %s", State, static_cast<int>(X), static_cast<int>(Y), bReady ? "ready" : "not ready");
        if (++Idle > MaxFrames) {
            Logf("RESULT FAIL: the worm did not come to rest or the navigation data never got ready (state 0x%X, data %s)", State, bReady ? "ready" : "not ready");
            Finished();
            return;
        }
        if ((State != StateStanding && State != StateReady) || !bReady) {
            Waited = 0;
            return;
        }
        if (++Waited < SettleFrames) return;
        static int Points[1024];
        int Count = NavPlan(static_cast<int>(X), static_cast<int>(Y), TargetX, TargetY, Points, 512, &Plan);
        //Not ready after all: ask again next frame.
        if (Count < 0) return;
        if (Count < 3) {
            Logf("RESULT FAIL: no flight from %d,%d to %d,%d (wkNav answered %d)", static_cast<int>(X), static_cast<int>(Y), TargetX, TargetY, Count);
            Finished();
            return;
        }
        //Fly from the take-off point on: the first point is where the worm stands.
        //Points are pixel numbers, the middle of a pixel is half a pixel on.
        //Corners almost on top of each other are merged.
        PathCount = 0;
        for (int I = 1; I < Count; ++I) {
            float PX = Points[I * 2] / 2.0f + 0.5f, PY = Points[I * 2 + 1] / 2.0f + 0.5f;
            bool bKeep = PathCount == 0 || I >= Count - 2 || fabsf(PX - Path[PathCount - 1][0]) + fabsf(PY - Path[PathCount - 1][1]) >= Merge;
            if (!bKeep) continue;
            Path[PathCount][0] = PX;
            Path[PathCount][1] = PY;
            ++PathCount;
        }
        Logf("flight from %d,%d to %d,%d: %d corners, %.2f fuel and %d frames expected%s", static_cast<int>(X), static_cast<int>(Y), Plan.LandX, Plan.LandY, Count,
             Plan.Fuel / 65536.0, Plan.Frames, Plan.bByGround ? " (also reachable by ground)" : "");
        for (int I = 0; I < PathCount; ++I) Logf("  corner %d: %.1f, %.1f", I, Path[I][0], Path[I][1]);
        Pilot = Worm;
        SetState(Worm, StateJetpack);
        FuelAtStart = Field<int>(Worm, WormFuel);
        Logf("jet pack on: state 0x%X, fuel %.2f", Field<int>(Worm, WormState), FuelAtStart / 65536.0);
        Phase = EPhase::Flying;
        Leg = 0;
        Flown = 0;
        return;
    }

    ++Flown;
    if (Flown % 10 == 0)
        Logf("  frame %4d: at %.1f, %.1f, speed %.2f, %.2f, fuel %.2f, state 0x%X, leg %d%s", Flown, X, Y, Field<int>(Worm, WormVX) / 65536.0, Field<int>(Worm, WormVY) / 65536.0,
             Field<int>(Worm, WormFuel) / 65536.0, State, Leg, Phase == EPhase::Landing ? " (landing)" : "");
    if (Flown > MaxFrames) return Result(false, "took too long", Worm);
    //The path ends at the approach point above the landing.
    //The last point is the landing itself.
    const int Last = PathCount - 2;
    if (Phase == EPhase::Flying) {
        if (State != StateJetpack) return Result(false, "the jet pack went off in flight", Worm);
        //Pinned: thrust against land holds the worm where it is while the fuel burns.
        Still = fabsf(X - SeenX) < 0.05f && fabsf(Y - SeenY) < 0.05f ? Still + 1 : 0;
        SeenX = X;
        SeenY = Y;
        if (EscapeLeft > 0) {
            //Ways out, in turn: straight up, then no thrust at all.
            --EscapeLeft;
            Press(Worm, Escapes % 2 == 1, false, false);
            return;
        }
        if (Flown > 20 && Still >= StuckFrames) {
            Still = 0;
            if (fabsf(X - Path[PathCount - 1][0]) <= PassWithin && fabsf(Y - Path[PathCount - 1][1]) <= PassWithin + 4) {
                Phase = EPhase::Landing;
                FramesAtApproach = Flown;
                Logf("at rest by the landing after %d frames; landing from here", Flown);
            } else if (++Escapes > MaxEscapes) {
                return Result(false, "stuck against the land", Worm);
            } else {
                EscapeLeft = EscapeFrames;
                Logf("  frame %4d: not moving at %.1f, %.1f; way out %d", Flown, X, Y, Escapes);
                return;
            }
        }
    }
    if (Phase == EPhase::Flying) {
        //Take-off: straight up to the first point.
        //Pushing sideways against a wall here pins the worm where it stands.
        if (Leg == 0 && Y > Path[0][1] + 1.0f) {
            float Drift = Path[0][0] - X;
            Press(Worm, true, Drift < -1.5f, Drift > 1.5f);
            return;
        }
        float Along = 0;
        int Saved = PathCount;
        PathCount = Last + 1;
        float Off = NearestOnPath(X, Y, Leg, &Leg, &Along);
        PathCount = Saved;
        WorstOff = Off > WorstOff ? Off : WorstOff;
        //The chased point: Ahead pixels further along the path, and the distance left to its end.
        float VX = Field<int>(Worm, WormVX) / 65536.0f, VY = Field<int>(Worm, WormVY) / 65536.0f;
        float Left = 0, ToCorner = 0, CX = Path[Leg][0] + (Path[Leg + 1 > Last ? Last : Leg + 1][0] - Path[Leg][0]) * Along;
        float CY = Path[Leg][1] + (Path[Leg + 1 > Last ? Last : Leg + 1][1] - Path[Leg][1]) * Along, Room = Ahead + AheadPerSpeed * sqrtf(VX * VX + VY * VY);
        float ChaseX = CX, ChaseY = CY;
        for (int I = Leg; I < Last; ++I) {
            float AX = I == Leg ? CX : Path[I][0], AY = I == Leg ? CY : Path[I][1];
            float DX = Path[I + 1][0] - AX, DY = Path[I + 1][1] - AY, Length = sqrtf(DX * DX + DY * DY);
            if (Room > 0 && Length > 0) {
                float Take = Room < Length ? Room : Length;
                ChaseX = AX + DX * Take / Length;
                ChaseY = AY + DY * Take / Length;
                Room -= Take;
            }
            Left += Length;
            if (I == Leg) ToCorner = Length;
        }
        float EX = Path[Last][0] - X, EY = Path[Last][1] - Y;
        float ToEnd = sqrtf(EX * EX + EY * EY);
        if (Left < Arrive && ToEnd < Arrive * 2) {
            Phase = EPhase::Landing;
            FramesAtApproach = Flown;
            Logf("at the approach point after %d frames; sinking", Flown);
        } else {
            float DX = ChaseX - X, DY = ChaseY - Y, Distance = sqrtf(DX * DX + DY * DY);
            //Off the path near its end the worm flies straight at the approach point, as fast as that distance allows.
            float Speed = MinSpeed + SlowFrom * (Left > ToEnd ? Left : ToEnd);
            float IntoCorner = SpeedAllowed(Leg, ToCorner, Last, CornerBraking);
            Speed = Speed > IntoCorner ? IntoCorner : Speed;
            Speed = Speed > Cruise ? Cruise : Speed;
            if (Distance < 0.01f) Distance = 0.01f;
            float WantVX = DX / Distance * Speed, WantVY = DY / Distance * Speed;
            //Slow down as a whole when the sideways speed could not be turned in time for a corner ahead.
            float Keep = SideScale(Leg, ToCorner, Last, WantVX, sqrtf(VX * VX + VY * VY));
            if (Keep * Speed < MinSpeed) Keep = MinSpeed / Speed;
            if (Keep < 1) {
                WantVX *= Keep;
                WantVY *= Keep;
            }
            //A leg that goes almost straight down is fallen, not flown: no thrust until it is time to brake for its end.
            float LegDX = Path[Leg + 1][0] - Path[Leg][0], LegDY = Path[Leg + 1][1] - Path[Leg][1];
            if (Leg < Last && LegDY > FallSteep * fabsf(LegDX) && Off < FallNear) {
                float Fall = SpeedAllowed(Leg, ToCorner, Last, FallBraking);
                WantVY = Fall > FallSpeed ? FallSpeed : Fall;
                //Across, hold the leg's line at this height.
                float LineX = Path[Leg][0] + LegDX * (Y + VY * 4 - Path[Leg][1]) / LegDY;
                WantVX = (LineX - X) * FallSide + LegDX / LegDY * VY;
                //Across, no faster than the corners ahead and the end of the path allow.
                float Most = Speed > 1 ? Speed : 1;
                WantVX = WantVX > Most ? Most : WantVX < -Most ? -Most : WantVX;
            }
            Steer(Worm, WantVX, WantVY);
            return;
        }
    }
    //Landing: hold the column and sink until the worm rests, then switch the pack off.
    if (State != StateJetpack) {
        int PX = static_cast<int>(X), PY = static_cast<int>(Y);
        bool bCloseBy = abs(PX - Plan.LandX) <= PassWithin && abs(PY - Plan.LandY) <= PassWithin;
        bool bStanding = State == StateStanding || State == StateReady;
        return Result(bCloseBy && bStanding, bCloseBy ? (bStanding ? "landed" : "ended in an unexpected state") : "ended away from the landing", Worm);
    }
    //Line up over the landing's column first; then sink, slowing for the ground.
    float Off = Path[PathCount - 1][0] - X, VX = Field<int>(Worm, WormVX) / 65536.0f, VY = Field<int>(Worm, WormVY) / 65536.0f;
    if (!bLinedUp && fabsf(Off) < LineUp && fabsf(VX) < 0.25f) bLinedUp = true;
    float WantVX = Off * 0.2f, Drop = Path[PathCount - 1][1] - Y;
    float Sink = Drop > 0 ? sqrtf(MinSpeed * MinSpeed + 2 * FallBraking * Drop) : MinSpeed;
    WantVX = WantVX > 1 ? 1 : WantVX < -1 ? -1 : WantVX;
    Press(Worm, VY + GravityLead > (bLinedUp ? (Sink > MaxSink ? MaxSink : Sink) : 0.0f), VX > WantVX + 0.05f, VX < WantVX - 0.05f);
    Rested = fabsf(X - LastX) < 0.01f && fabsf(Y - LastY) < 0.01f ? Rested + 1 : 0;
    if (Rested == 1 && bLinedUp) {
        FuelAtTouchdown = Field<int>(Worm, WormFuel);
        FramesAtTouchdown = Flown;
    }
    //On the ground the pack is left alone, so the wait burns nothing.
    if (Rested >= 1 && bLinedUp && Y > Path[PathCount - 1][1] - 2.0f) Press(Worm, false, false, false);
    LastX = X;
    LastY = Y;
    if (Rested >= RestFrames) {
        Press(Worm, false, false, false);
        SetState(Worm, StateStanding);
        Logf("at rest after %d frames; jet pack off, state 0x%X", Flown, Field<int>(Worm, WormState));
    }
}

//Walking the front end.

struct FSearch {
    int Id;
    HWND Found;
};

BOOL CALLBACK FindChild(HWND Window, LPARAM Param) {
    FSearch* Search = reinterpret_cast<FSearch*>(Param);
    if (GetDlgCtrlID(Window) != Search->Id || !IsWindowVisible(Window)) return TRUE;
    Search->Found = Window;
    return FALSE;
}

BOOL CALLBACK FindInThread(HWND Window, LPARAM Param) {
    EnumChildWindows(Window, FindChild, Param);
    return reinterpret_cast<FSearch*>(Param)->Found == nullptr;
}

//A visible control with this id in any of this thread's windows.
HWND Control(int Id) {
    FSearch Search = {Id, nullptr};
    EnumThreadWindows(GetCurrentThreadId(), FindInThread, reinterpret_cast<LPARAM>(&Search));
    return Search.Found;
}

void Press(HWND Button) {
    PostMessageA(GetParent(Button), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(Button), BN_CLICKED), reinterpret_cast<LPARAM>(Button));
    PressedAt = GetTickCount();
}

int DumpPress = 0; //Exploring the front end: a control id pressed once on the main menu, with the controls of each screen logged.
bool bDump = false;

BOOL CALLBACK DumpChild(HWND Window, LPARAM Param) {
    if (!IsWindowVisible(Window)) return TRUE;
    char Class[64] = "", Text[64] = "";
    GetClassNameA(Window, Class, sizeof(Class));
    GetWindowTextA(Window, Text, sizeof(Text));
    RECT R;
    GetWindowRect(Window, &R);
    unsigned* Sum = reinterpret_cast<unsigned*>(Param);
    if (Sum) *Sum = *Sum * 31 + GetDlgCtrlID(Window);
    else Logf("  control %d %s \"%s\" at %ld,%ld %ldx%ld", GetDlgCtrlID(Window), Class, Text, R.left, R.top, R.right - R.left, R.bottom - R.top);
    return TRUE;
}

BOOL CALLBACK DumpThread(HWND Window, LPARAM Param) {
    EnumChildWindows(Window, DumpChild, Param);
    return TRUE;
}

//Logs the visible controls whenever the set of them changes.
void DumpScreen() {
    static unsigned LastSum = 0;
    static DWORD LastAt = 0;
    if (GetTickCount() - LastAt < 1000) return;
    LastAt = GetTickCount();
    unsigned Sum = 0;
    EnumThreadWindows(GetCurrentThreadId(), DumpThread, reinterpret_cast<LPARAM>(&Sum));
    if (Sum == LastSum) return;
    LastSum = Sum;
    Logf("screen:");
    EnumThreadWindows(GetCurrentThreadId(), DumpThread, 0);
}

//The game's folder: this module sits beside WA.exe.
void GameFile(char* Out, size_t Size, const char* Name) {
    strcpy_s(Out, Size, LogPath);
    if (char* Slash = strrchr(Out, '\\')) *Slash = 0;
    strcat_s(Out, Size, Name);
}

//Has WA take the map the launcher prepared (DATA\wktest.thm: the type number and then the picture, see tools\wamap.py) into the screen's map object.
bool LoadMap() {
    static char Thm[MAX_PATH]; //The map object keeps the pointer.
    GameFile(Thm, sizeof(Thm), "\\DATA\\wktest.thm");
    if (GetFileAttributesA(Thm) == INVALID_FILE_ATTRIBUTES) {
        Logf("map: %s is missing", Thm);
        return false;
    }
    BYTE* Map = static_cast<BYTE*>(WkTestMapObject);
    __try {
        int Before = *reinterpret_cast<int*>(Map + MapType);
        int Result = reinterpret_cast<int(__stdcall*)(BYTE*, const char*)>(At<BYTE>(ShowMapFile))(Map, Thm);
        int After = *reinterpret_cast<int*>(Map + MapType);
        Logf("map \"%s\": WA %s it, map type %d -> %d", MapName, Result ? "took" : "refused", Before, After);
        return Result && After == PictureMap;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Logf("map \"%s\": fault in WA's map loader", MapName);
        return false;
    }
}

//A left click on a control, as WA's own list controls take it.
void Click(HWND Window, int X, int Y) {
    LPARAM At = MAKELPARAM(X, Y);
    SendMessageA(Window, WM_MOUSEMOVE, 0, At);
    SendMessageA(Window, WM_LBUTTONDOWN, MK_LBUTTON, At);
    SendMessageA(Window, WM_LBUTTONUP, 0, At);
}

//The front end with a map: the game creation screen, teams from its list, start.
void WalkWithMap() {
    if (Step == 0) {
        HWND Button = Control(MainCreateGame);
        if (!Button || !Control(MainLogo)) return;
        Logf("main menu: create a game, on map \"%s\"", MapName);
        Press(Button);
        Step = 10;
    } else if (Step == 10 || Step == 11) {
        HWND Teams = Control(CreateTeams);
        if (!Teams || !Control(CreateMap)) return;
        if (Step == 10) {
            if (!WkTestMapObject) {
                Logf("game screen: no map object seen; nothing started");
                Step = 13;
                return;
            }
            if (!LoadMap()) {
                Step = 13;
                return;
            }
        }
        //The first row of the barracks: a click moves that team into the game.
        Click(Teams, TeamRowX, TeamRowY);
        PressedAt = GetTickCount();
        Logf("game screen: team %d added", ++TeamsAdded);
        Step = TeamsAdded < TeamsWanted ? 11 : 12;
    } else if (Step == 12) {
        HWND Start = Control(CreateStart);
        if (!Start) return;
        Logf("game screen: start");
        Press(Start);
        Step = 13;
    }
}

//Called from the message loop: press the next button once its screen is up.
void Walk() {
    if (bDump) {
        DumpScreen();
        static bool bPressed = false;
        if (!bPressed && DumpPress && Control(MainLogo) && Control(DumpPress)) {
            bPressed = true;
            Logf("pressing %d", DumpPress);
            Press(Control(DumpPress));
        }
        return;
    }
    static DWORD Last = 0;
    DWORD Now = GetTickCount();
    if (Step == 2 || Step >= 13 || Now - Last < 200 || Now - PressedAt < 1500) return;
    Last = Now;
    if (MapName[0]) {
        WalkWithMap();
        return;
    }
    if (Step == 0) {
        HWND Button = Control(MainSinglePlayer);
        if (!Button || !Control(MainLogo)) return;
        Logf("main menu: single player");
        Press(Button);
        Step = 1;
    } else if (HWND Button = Control(SingleQuickGame)) {
        Logf("single player: quick game");
        Press(Button);
        Step = 2;
    }
}

typedef BOOL (WINAPI* FPeekMessageFn)(LPMSG, HWND, UINT, UINT, UINT);
typedef BOOL (WINAPI* FGetMessageFn)(LPMSG, HWND, UINT, UINT);
FPeekMessageFn NextPeekMessageA = PeekMessageA;
FGetMessageFn NextGetMessageA = GetMessageA;

BOOL WINAPI HookPeekMessageA(LPMSG Msg, HWND Window, UINT Min, UINT Max, UINT Remove) {
    Walk();
    return NextPeekMessageA(Msg, Window, Min, Max, Remove);
}

BOOL WINAPI HookGetMessageA(LPMSG Msg, HWND Window, UINT Min, UINT Max) {
    Walk();
    return NextGetMessageA(Msg, Window, Min, Max);
}

//Patching.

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
            void** Slot = reinterpret_cast<void**>(&Iat[I].u1.Function);
            DWORD Old = 0;
            if (!VirtualProtect(Slot, sizeof(void*), PAGE_READWRITE, &Old)) return false;
            *Previous = *Slot;
            *Slot = Replacement;
            DWORD Ignored = 0;
            VirtualProtect(Slot, sizeof(void*), Old, &Ignored);
            return true;
        }
    }
    return false;
}

DWORD ImageSize() {
    BYTE* Base = At<BYTE>(ImageBase);
    auto* Nt = reinterpret_cast<IMAGE_NT_HEADERS*>(Base + reinterpret_cast<IMAGE_DOS_HEADER*>(Base)->e_lfanew);
    return Nt->OptionalHeader.SizeOfImage;
}

//Sends one of WA's calls through Hook, which ends by jumping to the original target (kept in Next).
//Target is where the call must go in the WA build this module knows, 0 to check the bytes after it instead.
//A call that already leaves WA's code was hooked by another module first: it is taken as it is and chained to.
bool PatchCall(DWORD Address, void* Hook, void** Next, DWORD Target) {
    BYTE* Site = At<BYTE>(Address);
    LONG Rel = 0;
    __try {
        if (Site[0] != 0xE8) return false;
        memcpy(&Rel, Site + 1, sizeof(Rel));
        //Expects "call ...; mov ecx,[esp+24]" for the call before a match.
        BYTE* Goes = Site + 5 + Rel;
        bool bHooked = Goes < At<BYTE>(ImageBase) || Goes >= At<BYTE>(ImageBase) + ImageSize();
        if (Target ? !bHooked && Goes != At<BYTE>(Target) : Site[5] != 0x8B || Site[6] != 0x4C || Site[7] != 0x24 || Site[8] != 0x24) return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    DWORD Old = 0;
    if (!VirtualProtect(Site, 5, PAGE_EXECUTE_READWRITE, &Old)) return false;
    *Next = Site + 5 + Rel;
    LONG NewRel = static_cast<LONG>(reinterpret_cast<BYTE*>(Hook) - (Site + 5));
    memcpy(Site + 1, &NewRel, sizeof(NewRel));
    DWORD Ignored = 0;
    VirtualProtect(Site, 5, Old, &Ignored);
    FlushInstructionCache(GetCurrentProcess(), Site, 5);
    return true;
}
}

extern "C" void __cdecl WkTestBeforeMatch() { BeforeMatch(); }
extern "C" void __cdecl WkTestWormFrame(BYTE* Worm) {
    __try {
        FlightFrame(Worm);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (Phase != EPhase::Done) {
            Logf("RESULT FAIL: fault in the flight code");
            Finished();
        }
    }
}

extern "C" __declspec(naked) void WkTestWormHook() {
    __asm {
        pushad
        pushfd
        push eax
        call WkTestWormFrame
        add esp, 4
        popfd
        popad
        jmp dword ptr [WkTestWormContinue]
    }
}

extern "C" __declspec(naked) void WkTestLoadHook() {
    __asm {
        mov eax, [esp + 4]
        mov dword ptr [WkTestMapObject], eax
        jmp dword ptr [WkTestLoadContinue]
    }
}

extern "C" __declspec(naked) void WkTestCallHook() {
    __asm {
        pushad
        pushfd
        call WkTestBeforeMatch
        popfd
        popad
        jmp dword ptr [WkTestContinue]
    }
}

namespace {
//WA beeps and flashes its window when a player's turn comes up while another window is in front; a test match nobody plays does neither.
BOOL WINAPI QuietMessageBeep(UINT) { return TRUE; }
BOOL WINAPI QuietFlashWindow(HWND, BOOL) { return FALSE; }

//A test launch does not take the keyboard from the program in front: its windows come up without being activated.
//The player can still bring the game forward with the mouse or the task switcher.
int FocusRefused = 0;

bool PlayerSwitching() {
    const int Keys[] = {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_MENU, VK_LWIN, VK_RWIN};
    for (int Key : Keys)
        if (GetAsyncKeyState(Key) & 0x8000) return true;
    return false;
}

LRESULT CALLBACK KeepFocusAway(int Code, WPARAM WParam, LPARAM LParam) {
    if (Code == HCBT_ACTIVATE || Code == HCBT_SETFOCUS) {
        HWND Front = GetForegroundWindow();
        DWORD Owner = 0;
        if (Front) GetWindowThreadProcessId(Front, &Owner);
        const bool bMouse = Code == HCBT_ACTIVATE && LParam && reinterpret_cast<CBTACTIVATESTRUCT*>(LParam)->fMouse;
        //Another program is in front and the player did nothing to change that.
        if (Front && Owner != GetCurrentProcessId() && !bMouse && !PlayerSwitching()) {
            if (++FocusRefused <= 5) Logf("focus: activation refused, another program is in front");
            return 1;
        }
    }
    return CallNextHookEx(nullptr, Code, WParam, LParam);
}

void Install(HMODULE Self) {
    GetModuleFileNameA(Self, LogPath, MAX_PATH);
    if (char* Dot = strrchr(LogPath, '.')) strcpy_s(Dot, LogPath + MAX_PATH - Dot, ".log");
    if (!Argument("wktest", Scenario, sizeof(Scenario))) return; //An ordinary launch: leave no trace.
    DeleteFileA(LogPath);
    HMODULE Wa = GetModuleHandleA(nullptr);
    Delta = reinterpret_cast<DWORD>(Wa) - ImageBase;
    char Value[16];
    if (Argument("wklevel", Value, sizeof(Value))) CpuLevel = atoi(Value);
    if (Argument("wkworms", Value, sizeof(Value)) && atoi(Value) >= 1 && atoi(Value) <= 8) WormsPerTeam = atoi(Value);
    if (Argument("wkteamcount", Value, sizeof(Value)) && atoi(Value) >= 2 && atoi(Value) <= MaxTeams) TeamsWanted = atoi(Value);
    if (Argument("wkruns", Value, sizeof(Value)) && atoi(Value) > 1) Runs = atoi(Value);
    if (Argument("wkdump", Value, sizeof(Value))) {
        bDump = true;
        DumpPress = atoi(Value);
    }
    Logf("wkTest: scenario \"%s\", computer level %d", Scenario, CpuLevel);
    bool bFlight = strcmp(Scenario, "flight") == 0;
    if (Argument("wkto", Value, sizeof(Value)) && sscanf_s(Value, "%d,%d", &TargetX, &TargetY) != 2) TargetX = TargetY = -1;
    if (strcmp(Scenario, "cpu-vs-cpu") != 0 && strcmp(Scenario, "ai") != 0 && strcmp(Scenario, "mixed") != 0 && strcmp(Scenario, "players") != 0 && !bFlight) {
        Logf("unknown scenario; nothing was changed");
        Scenario[0] = 0;
        return;
    }
    if (!PatchCall(CallBeforeMatch, &WkTestCallHook, &WkTestContinue, 0)
        || (bFlight && !PatchCall(CallWormInput, &WkTestWormHook, &WkTestWormContinue, WormInput))) {
        Logf("this is not the WA 3.8.1 this module knows; nothing was changed");
        Scenario[0] = 0;
        return;
    }
    if (Argument("wkmap", MapName, sizeof(MapName))) {
        for (DWORD Call : LoadMapCalls) {
            if (PatchCall(Call, &WkTestLoadHook, &WkTestLoadContinue, LoadMapFile)) continue;
            Logf("map: WA's map loader is not where this module expects it; the quick game's map is used");
            MapName[0] = 0;
            break;
        }
    }
    bool bPeek = PatchImport(Wa, "USER32.dll", "PeekMessageA", &HookPeekMessageA, reinterpret_cast<void**>(&NextPeekMessageA));
    bool bGet = PatchImport(Wa, "USER32.dll", "GetMessageA", &HookGetMessageA, reinterpret_cast<void**>(&NextGetMessageA));
    if (!bPeek && !bGet) Logf("message loop not hooked; the front end will not be walked");
    void* Unused = nullptr;
    PatchImport(Wa, "USER32.dll", "MessageBeep", &QuietMessageBeep, &Unused);
    PatchImport(Wa, "USER32.dll", "FlashWindow", &QuietFlashWindow, &Unused);
    if (!Argument("wkfocus", Value, sizeof(Value)) || atoi(Value) == 0) SetWindowsHookExA(WH_CBT, &KeepFocusAway, nullptr, GetCurrentThreadId());
}
}

BOOL WINAPI DllMain(HINSTANCE Instance, DWORD Reason, LPVOID) {
    if (Reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(Instance);
        Install(Instance);
    }
    return TRUE;
}
