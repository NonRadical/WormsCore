//wkAI: a WormKit module that gives WormForge packs what a computer-controlled worm needs (WA 3.8.1).
//It adds two tables to the Lua of each match through wkLua.dll's native bridge: `nav` (navigation queries and moves) and `ai` (a few helpers and weapon use).
//It has no Lua of its own: the scripts are ordinary WormForge packs.
//A hook on the worm input call presses the keys of a move in progress, once a frame, for the worm with the turn.
#include "internal.h"
#include "game.h"
#include "move.h"
#include "repro.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <share.h>
#include <string>

extern "C" void __cdecl WkAiWormFrame(BYTE* Worm);
extern "C" void* WkAiWormContinue = nullptr;
//wkLua.dll's native bridge: Open is called on the Lua of every match, before the packs run.
//Packs ask for the module by name and lowest version in mod.toml: [requires] native = { wkAI = 1 }.
extern "C" __declspec(dllimport) int __cdecl wkLua_RegisterNative(const char* Name, unsigned ApiVersion, lua_CFunction Open);

DWORD Delta = 0;

namespace {
//Addresses are for WA.exe 3.8.1 as linked at 0x400000.
const DWORD ImageBase = 0x400000;
//The worm's frame routine (0x515650) calls its input routine (0x514AC0, worm in eax) here, once a frame for each worm.
const DWORD CallWormInput = 0x515D55, WormInput = 0x514AC0;
const DWORD SessionAddress = 0x7A0884, SessionRuntime = 0xA0, RuntimeWorld = 0x488, RuntimeRoot = 0x8;
const DWORD RootTurnTimer = 0x18C; //Milliseconds left on the turn clock.
const DWORD RootRetreatTimer = 0x178; //Milliseconds left to retreat, 0 until a weapon use starts it.
const DWORD RootWorld = 0x2C, WorldGameInfo = 0x24;
//The scheme's two retreat times in seconds, a byte each: the turn code at 0x5601E2 and 0x55D503 picks between them by the worm's state.
const DWORD InfoRetreat = 0xD92E;    //For a weapon used on the ground.
const DWORD InfoRetreatAir = 0xD92D; //For one used on the jet pack, a rope, a bungee or a parachute (the scheme editor's rope retreat time).

const DWORD WorldCollision = 0x528, CollisionLayers = 0x28, LayerSize = 0x10, LayerCount = 0x8, LayerItems = 0xC;
const DWORD EntityKind = 0x20;
const DWORD WormHandleMessage = 0x510B40, TeamGetAmmo = 0x5225E0, WormSelectWeapon = 0x51AE50;
const int VtableSetState = 0x38 / 4;
//The stock computer player is an object whose message handler (0x54B770, second slot of the table at 0x669D58) resumes its thinking on message 2, once a frame.
const DWORD CpuHandlerSlot = 0x669D5C, CpuHandler = 0x54B770;
const DWORD CpuMessageFrame = 2;
//A team's record in GameInfo starts with who plays it as a signed byte: negative is a computer.
const DWORD InfoTeams = 0x450, InfoTeamSize = 0xBB8;
const int MaxTeams = 6;
const int LayerWorms = 2, KindWorm = 0x12;
const unsigned FreshCalls = 64; //Hook calls (one per worm a frame) after which the remembered turn worm is no longer trusted.

//Raised when `nav` or `ai` changes in a way packs written for the old one cannot use.
const unsigned ApiVersion = 7;

char LogPath[MAX_PATH] = "";
bool bFaulted = false;     //The hook failed: it does nothing more until the next match.
BYTE* FrameWorm = nullptr; //The worm with the turn, as the hook last saw it.
unsigned HookCalls = 0, FrameWormAt = 0;
bool bRetreatLogged = false;
bool bStockCpuOff = false; //A pack has taken the computer's worms over for this match.

BYTE* World() {
    BYTE* Session = *At<BYTE*>(SessionAddress);
    BYTE* Runtime = Session ? Field<BYTE*>(Session, SessionRuntime) : nullptr;
    return Runtime ? Field<BYTE*>(Runtime, RuntimeWorld) : nullptr;
}

//Calls Fn for every worm among the things worms collide with; a worm in the air is not one of them.
template <class F> void ForWorms(F Fn) {
    BYTE* Match = World();
    BYTE* Collision = Match ? Field<BYTE*>(Match, WorldCollision) : nullptr;
    if (!Collision) return;
    BYTE* Layer = Collision + CollisionLayers + LayerWorms * LayerSize;
    int Count = Field<int>(Layer, LayerCount);
    BYTE** Items = Field<BYTE**>(Layer, LayerItems);
    for (int I = 0; I < Count && I < 256; ++I)
        if (Items[I] && Field<int>(Items[I], EntityKind) == KindWorm) Fn(Items[I]);
}

//WormForge's worm.id: the key WA itself uses for a worm.
int WormId(BYTE* Worm) {
    return Field<int>(Worm, Game::WormTeam) * 16 + Field<int>(Worm, Game::WormIndex);
}

//ai.tick(): calls the on_done of a move that has ended; a pack calls it once a frame.
int AiTick(lua_State* L) {
    MoveTick(L);
    return 0;
}

//ai.arg(name): the value of "name=value" on the game's command line, or nil.
int AiArg(lua_State* L) {
    const char* Name = luaL_checkstring(L, 1);
    const char* Line = GetCommandLineA();
    size_t Length = strlen(Name);
    for (const char* P = Line; (P = strstr(P, Name)) != nullptr; P += Length) {
        if ((P != Line && P[-1] != ' ' && P[-1] != '"') || P[Length] != '=') continue;
        lua_pushlstring(L, P + Length + 1, strcspn(P + Length + 1, " \""));
        return 1;
    }
    lua_pushnil(L);
    return 1;
}

//ai.clock_ms(): milliseconds on the machine's clock, for timing a script.
//Nothing may be decided by it: it differs from run to run.
int AiClock(lua_State* L) {
    LARGE_INTEGER Now, Rate;
    QueryPerformanceCounter(&Now);
    QueryPerformanceFrequency(&Rate);
    lua_pushnumber(L, Now.QuadPart * 1000.0 / Rate.QuadPart);
    return 1;
}

//status:time_remaining(): seconds the worm still has, which is the retreat time once that runs, or nil.
int TurnTimeRemaining(lua_State* L) {
    double Seconds = TurnSecondsLeft();
    if (Seconds < 0) lua_pushnil(L);
    else lua_pushnumber(L, Seconds);
    return 1;
}

//status:is_in_retreat_time(): whether a weapon use has started the retreat clock.
int TurnIsInRetreatTime(lua_State* L) {
    lua_pushboolean(L, InRetreat());
    return 1;
}

//status:retreat_time([flying]): seconds of retreat the scheme gives after a weapon use, or nil.
//`flying` picks the value for a worm in the air; left out, it is whether the worm with the turn flies now.
int TurnRetreatTime(lua_State* L) {
    int Flying = lua_gettop(L);
    bool bFlying = Flying > 0 && lua_isboolean(L, Flying) ? lua_toboolean(L, Flying) != 0 : FrameWorm && HookCalls - FrameWormAt < FreshCalls && Game::Flying(FrameWorm);
    double Seconds = RetreatSeconds(bFlying);
    if (Seconds < 0) lua_pushnil(L);
    else lua_pushnumber(L, Seconds);
    return 1;
}

//ai.turn_status(): an object whose calls read the turn as it is when they are made.
int AiTurnStatus(lua_State* L) {
    const luaL_Reg Functions[] = {{"time_remaining", TurnTimeRemaining}, {"is_in_retreat_time", TurnIsInRetreatTime}, {"retreat_time", TurnRetreatTime}, {nullptr, nullptr}};
    luaL_newlib(L, Functions);
    return 1;
}

BYTE* GameInfo() {
    BYTE* Match = World();
    return Match ? Field<BYTE*>(Match, WorldGameInfo) : nullptr;
}

//ai.is_cpu(worm): true when the worm's team is played by the computer.
int AiIsCpu(lua_State* L) {
    lua_getfield(L, 1, "id");
    int Team = static_cast<int>(lua_tointeger(L, -1)) / 16;
    BYTE* Info = GameInfo();
    bool bCpu = Info && Team >= 1 && Team <= MaxTeams && static_cast<signed char>(Info[InfoTeams + (Team - 1) * InfoTeamSize]) < 0;
    lua_pushboolean(L, bCpu);
    return 1;
}

//ai.leave_match(): ends the match as quitting from the Escape menu does, for tests that have nothing left to do.
int AiLeaveMatch(lua_State* L) {
    const DWORD SessionPointer = 0x7A0884, SessionLeave = 0x3C;
    BYTE* Session = *reinterpret_cast<BYTE**>(SessionPointer + Delta);
    if (Session) Field<int>(Session, SessionLeave) = 1;
    lua_pushboolean(L, Session != nullptr);
    return 1;
}

//ai.peek(address, offset): the 32-bit value there, nil when it cannot be read; for test scripts that measure the game.
int AiPeek(lua_State* L) {
    BYTE* At = reinterpret_cast<BYTE*>(static_cast<uintptr_t>(static_cast<unsigned long>(static_cast<long long>(luaL_checknumber(L, 1))))) + luaL_optinteger(L, 2, 0);
    if (IsBadReadPtr(At, 4)) return 0;
    lua_pushinteger(L, *reinterpret_cast<int*>(At));
    return 1;
}

//ai.replace_cpu(on): while on, the stock computer player does not think, so its worms are the pack's to move; off again at the next match.
int AiReplaceCpu(lua_State* L) {
    bStockCpuOff = lua_toboolean(L, 1) != 0;
    Logf("the stock computer player is %s for this match", bStockCpuOff ? "off: a pack moves its worms" : "on");
    return 0;
}

struct FUnwindProbe {
    bool* Flag;
    ~FUnwindProbe() { *Flag = true; }
};
bool bProbeUnwound = false;

int RaiseOverObject(lua_State* L) {
    FUnwindProbe Probe = {&bProbeUnwound};
    return luaL_error(L, "probe");
}

//True when a Lua error raised in this module destroys the C++ objects it passes; the bindings count on that.
bool ErrorsUnwind(lua_State* L) {
    bProbeUnwound = false;
    lua_pushcfunction(L, RaiseOverObject);
    lua_pcall(L, 0, 0, 0);
    lua_pop(L, 1);
    return bProbeUnwound;
}

int Open(lua_State* L) {
    MoveReset();
    WeaponsReset();
    StatsReset();
    FrameWorm = nullptr;
    bFaulted = false;
    bStockCpuOff = false;
    if (!ErrorsUnwind(L)) return luaL_error(L, "wkAI.dll: Lua errors do not unwind C++ objects in this build (it must be compiled with /EHa)");
    OpenNav(L);
    OpenMove(L);
    const luaL_Reg Functions[] = {{"tick", AiTick}, {"arg", AiArg}, {"turn_status", AiTurnStatus}, {"clock_ms", AiClock}, {"is_cpu", AiIsCpu}, {"replace_cpu", AiReplaceCpu}, {"leave_match", AiLeaveMatch}, {"peek", AiPeek}, {nullptr, nullptr}};
    luaL_newlib(L, Functions);
    OpenWeapons(L);
    OpenShot(L);
    OpenRepro(L);
    OpenStats(L);
    lua_setglobal(L, "ai");
    bRetreatLogged = false;
    Logf("match started: nav and ai added to the match's Lua");
    return 0;
}

void WormFrame(BYTE* Worm) {
    ++HookCalls;
    if (!Worm || !Field<int>(Worm, Game::WormTurn)) return;
    FrameWorm = Worm;
    FrameWormAt = HookCalls;
    if (!bRetreatLogged) {
        bRetreatLogged = true;
        Logf("the scheme's retreat time is %.0f s on the ground and %.0f s in the air", RetreatSeconds(false), RetreatSeconds(true));
    }
    if (bFaulted) return;
    WeaponsFrame(Worm);
    MoveFrame(Worm);
}

//Sends WA's call through Hook, which ends by jumping to where the call went before (kept in Next).
//Another module may have hooked the call first: then it goes to that hook, and so on to WA's routine.
bool PatchCall(DWORD Address, void* Hook, void** Next) {
    BYTE* Site = At<BYTE>(Address);
    LONG Rel = 0;
    __try {
        if (Site[0] != 0xE8) return false;
        memcpy(&Rel, Site + 1, sizeof(Rel));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    BYTE* Base = At<BYTE>(ImageBase);
    auto* Nt = reinterpret_cast<IMAGE_NT_HEADERS*>(Base + reinterpret_cast<IMAGE_DOS_HEADER*>(Base)->e_lfanew);
    BYTE* Goes = Site + 5 + Rel;
    bool bHooked = Goes < Base || Goes >= Base + Nt->OptionalHeader.SizeOfImage;
    if (!bHooked && Goes != At<BYTE>(WormInput)) return false;
    DWORD Old = 0;
    if (!VirtualProtect(Site, 5, PAGE_EXECUTE_READWRITE, &Old)) return false;
    *Next = Goes;
    LONG NewRel = static_cast<LONG>(reinterpret_cast<BYTE*>(Hook) - (Site + 5));
    memcpy(Site + 1, &NewRel, sizeof(NewRel));
    DWORD Ignored = 0;
    VirtualProtect(Site, 5, Old, &Ignored);
    FlushInstructionCache(GetCurrentProcess(), Site, 5);
    return true;
}
}

void Logf(const char* Format, ...) {
    FILE* File = nullptr;
    for (int Try = 0; Try < 20 && !File; ++Try) {
        File = _fsopen(LogPath, "a", _SH_DENYNO);
        if (!File) Sleep(1);
    }
    if (!File) return;
    va_list Args;
    va_start(Args, Format);
    vfprintf(File, Format, Args);
    va_end(Args);
    fputc('\n', File);
    fclose(File);
}

bool ToPosition(lua_State* L, int Index, int* X, int* Y) {
    //A WormForge worm is userdata with fields; a plain position is a table.
    if (!lua_istable(L, Index) && !lua_isuserdata(L, Index)) return false;
    Index = lua_absindex(L, Index);
    lua_getfield(L, Index, "x");
    lua_getfield(L, Index, "y");
    bool bOk = lua_isnumber(L, -2) && lua_isnumber(L, -1);
    if (bOk) {
        *X = static_cast<int>(lua_tonumber(L, -2));
        *Y = static_cast<int>(lua_tonumber(L, -1));
    }
    lua_pop(L, 2);
    return bOk;
}

int ToWormId(lua_State* L, int Index) {
    if (!lua_isuserdata(L, Index)) return -1;
    lua_getfield(L, Index, "id");
    int Id = lua_isinteger(L, -1) ? static_cast<int>(lua_tointeger(L, -1)) : -1;
    lua_pop(L, 1);
    return Id;
}

BYTE* WormById(int Id) {
    if (Id < 0) return nullptr;
    BYTE* Found = nullptr;
    ForWorms([&](BYTE* Worm) {
        if (WormId(Worm) == Id) Found = Worm;
    });
    if (!Found && FrameWorm && HookCalls - FrameWormAt < FreshCalls && WormId(FrameWorm) == Id) Found = FrameWorm;
    return Found;
}

void Game::SetState(BYTE* Worm, int State) {
    typedef void (__thiscall* FSetState)(BYTE*, int);
    reinterpret_cast<FSetState>(Field<void**>(Worm, 0)[VtableSetState])(Worm, State);
}

void Game::Message(BYTE* Worm, DWORD Message) {
    typedef void (__thiscall* FHandle)(BYTE*, BYTE*, DWORD, DWORD, BYTE*);
    reinterpret_cast<FHandle>(At<BYTE>(WormHandleMessage))(Worm, Worm, Message, 0, nullptr);
}

//WA's routine takes the team in eax, the weapon in edx and the team arena in esi.
int Game::Ammo(BYTE* Worm, int Weapon) {
    BYTE* Match = Field<BYTE*>(Worm, EntityWorld);
    if (!Match || Weapon <= 0 || Weapon >= WeaponCount) return 0;
    BYTE* Arena = Match + WorldTeamArena;
    int Team = Field<int>(Worm, Game::WormTeam), Result = 0;
    void* Routine = At<BYTE>(TeamGetAmmo);
    __asm {
        mov eax, Team
        mov edx, Weapon
        mov esi, Arena
        call Routine
        mov Result, eax
    }
    return Result;
}

//WA's routine takes the worm in edi and (weapon, ammo) on the stack, which it removes.
void Game::SelectWeapon(BYTE* Worm, int Weapon, int Ammo) {
    void* Routine = At<BYTE>(WormSelectWeapon);
    __asm {
        mov edi, Worm
        push Ammo
        push Weapon
        call Routine
    }
}

namespace {
BYTE* Root() {
    BYTE* Session = *At<BYTE*>(SessionAddress);
    BYTE* Runtime = Session ? Field<BYTE*>(Session, SessionRuntime) : nullptr;
    return Runtime ? Field<BYTE*>(Runtime, RuntimeRoot) : nullptr;
}
}

bool InRetreat() {
    BYTE* Top = Root();
    return Top && Field<int>(Top, RootRetreatTimer) > 0;
}

//In the air the game takes the longer of the two times.
double RetreatSeconds(bool bFlying) {
    BYTE* Top = Root();
    BYTE* World = Top ? Field<BYTE*>(Top, RootWorld) : nullptr;
    BYTE* Info = World ? Field<BYTE*>(World, WorldGameInfo) : nullptr;
    if (!Info) return -1;
    return bFlying && Info[InfoRetreatAir] > Info[InfoRetreat] ? Info[InfoRetreatAir] : Info[InfoRetreat];
}

//The turn clock stands still during retreat, so the retreat clock is the one that counts then.
double TurnSecondsLeft() {
    BYTE* Top = Root();
    if (!Top) return -1;
    int Ms = Field<int>(Top, InRetreat() ? RootRetreatTimer : RootTurnTimer);
    return Ms < 0 || Ms > 3600000 ? -1 : Ms / 1000.0;
}

extern "C" void __cdecl WkAiWormFrame(BYTE* Worm) {
    __try {
        WormFrame(Worm);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (!bFaulted) Logf("fault in the move code; nothing more is done until the next match");
        bFaulted = true;
    }
}

extern "C" __declspec(naked) void WkAiWormHook() {
    __asm {
        pushad
        pushfd
        push eax
        call WkAiWormFrame
        add esp, 4
        popfd
        popad
        jmp dword ptr [WkAiWormContinue]
    }
}

void* WkAiCpuContinue = nullptr;
extern "C" BYTE WkAiCpuOff() {
    return bStockCpuOff;
}

//Swallows the computer player's frame message while a pack has its worms; everything else goes to WA's handler.
extern "C" __declspec(naked) void WkAiCpuHook() {
    __asm {
        cmp dword ptr [esp + 8], 2
        jne Pass
        push ecx
        call WkAiCpuOff
        pop ecx
        test al, al
        jz Pass
        ret 0x10
    Pass:
        jmp dword ptr [WkAiCpuContinue]
    }
}

//Puts the hook in the computer player's table of routines; false when the slot does not hold WA's handler.
bool PatchCpuHandler() {
    void** Slot = At<void*>(CpuHandlerSlot);
    if (*Slot != At<BYTE>(CpuHandler)) return false;
    DWORD Old = 0, Ignored = 0;
    if (!VirtualProtect(Slot, sizeof(void*), PAGE_READWRITE, &Old)) return false;
    WkAiCpuContinue = *Slot;
    *Slot = &WkAiCpuHook;
    VirtualProtect(Slot, sizeof(void*), Old, &Ignored);
    return true;
}

BOOL WINAPI DllMain(HINSTANCE Instance, DWORD Reason, LPVOID) {
    if (Reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(Instance);
    GetModuleFileNameA(Instance, LogPath, MAX_PATH);
    if (char* Dot = strrchr(LogPath, '.')) strcpy_s(Dot, LogPath + MAX_PATH - Dot, ".log");
    DeleteFileA(LogPath);
    Delta = reinterpret_cast<DWORD>(GetModuleHandleA(nullptr)) - ImageBase;
    if (!PatchCall(CallWormInput, &WkAiWormHook, &WkAiWormContinue)) {
        Logf("this is not the WA 3.8.1 this module knows; nothing was changed");
        return TRUE;
    }
    if (!PatchCpuHandler()) Logf("the computer player's handler is not where expected: the stock computer stays on");
    wkLua_RegisterNative("wkAI", ApiVersion, Open);
    Logf("wkAI loaded and registered with wkLua.dll as wkAI version %u", ApiVersion);
    return TRUE;
}

unsigned FrameNumber() {
    return HookCalls;
}

BYTE* GameWorld() {
    return World();
}
