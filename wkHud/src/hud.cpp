//Hook points on every piece of Worms Armageddon 3.8.1's in-match UI.
//WA draws a match by queueing draw commands.
//Each UI piece is one or more fixed call sites of the queue's "add" functions and of the function that bakes a text bitmap.
//Those calls are rerouted through a small stub per site, so a piece can be hidden, moved or redrawn without touching the rest.
#include "internal.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>

#define SITE(Address, Target, StackBytes, Kind, Name, Fix) {Address, Target, StackBytes, Kind, Name, Fix},
extern const FSite Sites[] = {
#include "sites.inc"
};
#undef SITE
extern const int SiteCount = sizeof(Sites) / sizeof(Sites[0]);
DWORD Delta = 0;

char LogPath[MAX_PATH] = "";

void Logf(const char* Format, ...) {
    FILE* F = nullptr;
    if (fopen_s(&F, LogPath, "a") != 0 || !F) return;
    va_list Args;
    va_start(Args, Format);
    vfprintf(F, Format, Args);
    va_end(Args);
    fputc('\n', F);
    fclose(F);
}

namespace {
const DWORD ImageBase = 0x400000;

struct FState { FWkHudCallback Callback; void* User; };
const int MaxSites = 512;
FState States[MaxSites] = {};
int QueueSite = -1; //The site where WA draws its command queue.

const char* const OptionsKey = "Software\\Team17SoftwareLTD\\WormsArmageddon\\Options";
const char* const OptionLog = "WkHudLog"; //1: log the first calls of every site to wkHud.log.
const int LogBudget = 6;

int Parents[32]; //Call sites currently running, outermost first.
int ParentDepth = 0;
DWORD ReturnSlots[MaxSites] = {}; //Where a running Call site returns to.
bool bLogging = false;
int Logged[MaxSites] = {};
DWORD LoggedText[MaxSites] = {};

HMODULE SelfModule = nullptr;
int Hooked = 0;

}

//Per site: its address, how often it ran, and whether it is hidden.
//Readable from outside for tools.
extern "C" __declspec(dllexport) FWkHudSiteInfo wkHud_table[512] = {};

namespace {
//Copies the text argument of a Text site, safe against a bad pointer.
void CopyText(const char* Text, char* Out, int Size) {
    Out[0] = 0;
    __try {
        int I = 0;
        for (; I < Size - 1 && Text[I]; ++I) Out[I] = Text[I];
        Out[I] = 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Out[0] = 0;
    }
}

void LogCall(int Index, const FWkHudCall& Call) {
    const FSite& Site = Sites[Index];
    const char* Parent = Call.Parent >= 0 ? Sites[Call.Parent].Name : "-";
    const DWORD* A = Call.Args;
    const FWkHudRegs* R = Call.Regs;
    if (Site.Kind == EWkHudKind::Text) {
        char Text[96];
        CopyText(reinterpret_cast<const char*>(A[1]), Text, sizeof(Text));
        DWORD Hash = 5381;
        for (const char* C = Text; *C; ++C) Hash = Hash * 33 + static_cast<BYTE>(*C);
        if (Logged[Index] && Hash == LoggedText[Index]) return;
        LoggedText[Index] = Hash;
        Logf("%s [in %s] text \"%s\" font %ld fill %ld border %ld scale %ld box %08lX", Site.Name, Parent, Text, A[2], A[3], A[4], A[7], A[0]);
    } else if (Site.Kind == EWkHudKind::ScreenBitmap) {
        Logf("%s [in %s] screen bitmap x %ld y %ld size %ldx%ld layer %ld", Site.Name, Parent,
             static_cast<long>(A[1]) >> 16, static_cast<long>(R->Edx) >> 16, A[4], A[5], A[0]);
    } else if (Site.Kind == EWkHudKind::Bitmap) {
        Logf("%s [in %s] world bitmap x %ld y %ld size %ldx%ld", Site.Name, Parent,
             static_cast<long>(A[1]) >> 16, static_cast<long>(R->Edx) >> 16, A[3], A[4]);
    } else if (Site.Kind == EWkHudKind::EntityBitmap) {
        Logf("%s [in %s] world bitmap x %ld y %ld entity %08lX", Site.Name, Parent, static_cast<long>(A[2]) >> 16, static_cast<long>(A[3]) >> 16, A[0]);
    } else if (Site.Kind == EWkHudKind::Sprite || Site.Kind == EWkHudKind::ScreenSprite) {
        Logf("%s [in %s] sprite %ld frame %ld x %ld y %ld", Site.Name, Parent, A[2] & 0xFFFF, A[3],
             static_cast<long>(A[1]) >> 16, static_cast<long>(R->Eax) >> 16);
    } else {
        Logf("%s [in %s] ran", Site.Name, Parent);
    }
    ++Logged[Index];
}

//Called by a site's stub with the registers WA had at the call.
//Nonzero skips WA's own call.
int __cdecl Dispatch(int Index, FWkHudRegs* Regs) {
    FWkHudSiteInfo& Info = wkHud_table[Index];
    ++Info.Hits;
    int Skip = Info.bHidden ? 1 : 0;
    FState& State = States[Index];
    int Parent = ParentDepth > 0 ? Parents[ParentDepth - 1] : -1;
    if (State.Callback || (bLogging && Logged[Index] < LogBudget)) {
        FWkHudCall Call = {Index, Sites[Index].Kind, Sites[Index].Name, Parent, Regs, reinterpret_cast<DWORD*>(Regs + 1) + 1, State.User};
        if (bLogging && Logged[Index] < LogBudget) LogCall(Index, Call);
        if (State.Callback && State.Callback(&Call)) Skip = 1;
    }
    //A text site returns the bitmap the next draw uses, so it cannot be skipped.
    if (Sites[Index].Kind == EWkHudKind::Text) {
        FontNoteText(reinterpret_cast<DWORD*>(Regs + 1) + 1);
        return 0;
    }
    if (Skip) return 1;
    DWORD* Args = reinterpret_cast<DWORD*>(Regs + 1) + 1;
    if (Sites[Index].Fix != FixNone) FixedTag(Index, Regs, Args);
    if (Index == QueueSite) FixedBeforeWorld(Regs, Args);
    if (Sites[Index].Kind == EWkHudKind::Call && ParentDepth < 32) Parents[ParentDepth++] = Index;
    return 0;
}

//Called when a Call site's function has returned.
void __cdecl Leave(int Index) {
    while (ParentDepth > 0 && Parents[--ParentDepth] != Index) {}
    if (Sites[Index].Fix != FixNone) FixedLeave(Index);
}

BYTE* Emit32(BYTE* P, DWORD Value) {
    memcpy(P, &Value, 4);
    return P + 4;
}

//The stub is: pushad; push esp; push index; call Dispatch; add esp, 8; test eax, eax; popad; jnz skip; jmp target; skip: ret n.
//A Call site instead calls the target itself, so that Leave() runs when the function is done.
BYTE* WriteStub(BYTE* P, int Index, BYTE* Target, WORD StackBytes, bool bWrap) {
    *P++ = 0x60;
    *P++ = 0x54;
    *P++ = 0x68; P = Emit32(P, static_cast<DWORD>(Index));
    *P++ = 0xE8; P = Emit32(P, static_cast<DWORD>(reinterpret_cast<BYTE*>(&Dispatch) - (P + 4)));
    *P++ = 0x83; *P++ = 0xC4; *P++ = 0x08;
    *P++ = 0x85; *P++ = 0xC0;
    *P++ = 0x61;
    if (!bWrap) {
        *P++ = 0x75; *P++ = 0x05;
        *P++ = 0xE9; P = Emit32(P, static_cast<DWORD>(Target - (P + 4)));
    } else {
        DWORD Slot = reinterpret_cast<DWORD>(&ReturnSlots[Index]);
        *P++ = 0x75; *P++ = 0x21;
        *P++ = 0x8F; *P++ = 0x05; P = Emit32(P, Slot); //Pop [slot].
        *P++ = 0xE8; P = Emit32(P, static_cast<DWORD>(Target - (P + 4)));
        *P++ = 0x60;
        *P++ = 0x68; P = Emit32(P, static_cast<DWORD>(Index));
        *P++ = 0xE8; P = Emit32(P, static_cast<DWORD>(reinterpret_cast<BYTE*>(&Leave) - (P + 4)));
        *P++ = 0x83; *P++ = 0xC4; *P++ = 0x04;
        *P++ = 0x61;
        *P++ = 0xFF; *P++ = 0x35; P = Emit32(P, Slot); //Push [slot].
        *P++ = 0xC3;
    }
    *P++ = 0xC2; *P++ = static_cast<BYTE>(StackBytes); *P++ = static_cast<BYTE>(StackBytes >> 8);
    return P;
}

bool PatchSite(int Index, BYTE*& Stub) {
    const FSite& Site = Sites[Index];
    BYTE* At = reinterpret_cast<BYTE*>(Site.Address + Delta);
    BYTE* Expected = reinterpret_cast<BYTE*>(Site.Target + Delta);
    LONG Rel = 0;
    __try {
        if (At[0] != 0xE8) return false;
        memcpy(&Rel, At + 1, 4);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    if (At + 5 + Rel != Expected) return false;
    BYTE* Entry = Stub;
    Stub = WriteStub(Stub, Index, Expected, Site.StackBytes, Site.Kind == EWkHudKind::Call);
    DWORD Old = 0;
    if (!VirtualProtect(At, 5, PAGE_EXECUTE_READWRITE, &Old)) return false;
    LONG NewRel = static_cast<LONG>(Entry - (At + 5));
    memcpy(At + 1, &NewRel, 4);
    DWORD Ignored = 0;
    VirtualProtect(At, 5, Old, &Ignored);
    return true;
}

int Find(const char* Name, int From);

void Install() {
    GetModuleFileNameA(SelfModule, LogPath, MAX_PATH);
    if (char* Dot = strrchr(LogPath, '.')) strcpy_s(Dot, LogPath + MAX_PATH - Dot, ".log");
    DeleteFileA(LogPath);
    Delta = reinterpret_cast<DWORD>(GetModuleHandleA(nullptr)) - ImageBase;
    Logf("wkHud loaded");
    HKEY Key = nullptr;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, OptionsKey, 0, KEY_QUERY_VALUE, &Key) == ERROR_SUCCESS) {
        DWORD Value = 0, Size = sizeof(Value), Type = 0;
        if (RegQueryValueExA(Key, OptionLog, nullptr, &Type, reinterpret_cast<BYTE*>(&Value), &Size) == ERROR_SUCCESS && Type == REG_DWORD)
            bLogging = Value == 1;
        RegCloseKey(Key);
    }
    BYTE* Stubs = static_cast<BYTE*>(VirtualAlloc(nullptr, SiteCount * 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!Stubs) {
        Logf("no memory for stubs; nothing was changed");
        return;
    }
    BYTE* Next = Stubs;
    for (int I = 0; I < SiteCount; ++I) {
        wkHud_table[I].Address = Sites[I].Address;
        if (PatchSite(I, Next)) ++Hooked;
        else Logf("site %s at 0x%lX is not what WA 3.8.1 has there; left alone", Sites[I].Name, Sites[I].Address);
    }
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    QueueSite = Find("render.queue", 0);
    FixedInstall();
    Logf("%d of %d sites hooked", Hooked, SiteCount);
}

int Find(const char* Name, int From) {
    for (int I = From; I < SiteCount; ++I)
        if (strcmp(Sites[I].Name, Name) == 0) return I;
    return -1;
}
}

//Public interface.

WKHUD_API int __cdecl wkHud_Count() {
    return SiteCount;
}

WKHUD_API const char* __cdecl wkHud_Name(int Site) {
    return Site >= 0 && Site < SiteCount ? Sites[Site].Name : nullptr;
}

WKHUD_API int __cdecl wkHud_Kind(int Site) {
    return Site >= 0 && Site < SiteCount ? static_cast<int>(Sites[Site].Kind) : -1;
}

WKHUD_API int __cdecl wkHud_Find(const char* Name, int From) {
    return Name ? Find(Name, From < 0 ? 0 : From) : -1;
}

WKHUD_API void __cdecl wkHud_SetHidden(int Site, int bHidden) {
    if (Site >= 0 && Site < SiteCount) wkHud_table[Site].bHidden = bHidden ? 1 : 0;
}

WKHUD_API void __cdecl wkHud_SetCallback(int Site, FWkHudCallback Callback, void* User) {
    if (Site < 0 || Site >= SiteCount) return;
    States[Site].User = User;
    States[Site].Callback = Callback;
}

BOOL WINAPI DllMain(HINSTANCE Instance, DWORD Reason, LPVOID) {
    if (Reason == DLL_PROCESS_ATTACH) {
        SelfModule = Instance;
        DisableThreadLibraryCalls(Instance);
        Install();
    }
    return TRUE;
}
