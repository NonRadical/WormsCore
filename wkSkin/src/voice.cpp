//Voices from team folders (WA 3.8.1 addresses).
//WA loads speech at match start: routine 0x571A70 calls 0x571660 once a team with the banks' folder and the bank's name, which loads <folder>\<bank>\<line>.wav
//for each row of the line table 0x6AF770 through 0x571530 (a list of loaded files by key, sound slots from 127 up) and stores the slot
//in a table in the game's globals, 60 lines a team. A team folder's voice is given to that call in place of WA's folder.
//A worm's own voice is loaded the same way, its slots kept here instead of in the table, and swapped in where a sound is queued for a worm.
#include "voice.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cctype>
#include <cstring>

namespace Voice {
namespace {
const DWORD ImageBase = 0x400000;
//The call to the bank loader, the loader and the routine that loads one line (esi = the loader object).
const DWORD BankCall = 0x571AC0, BankLoader = 0x571660, LineLoader = 0x571530, LineTable = 0x6AF770;
//Where sounds are queued with the entity that makes them: 0x546E20 (ecx = entity) and 0x546C20 (eax = entity), the slot first on the stack.
const DWORD QueueLocal = 0x546E20, QueueWorm = 0x546C20;
//The reaction routine 0x50B110 has the worm nearest to something say a line through this call to the local sound routine.
const DWORD ReactionCall = 0x50B229, PlayLocal = 0x4FDFE0;
const BYTE QueueLocalBytes[] = {0x8B, 0x51, 0x2C, 0x8B, 0x82, 0x40, 0x81, 0x00, 0x00};
const BYTE QueueWormBytes[] = {0x51, 0x8B, 0x40, 0x2C, 0x8B, 0x48, 0x24};
const DWORD LoaderGlobals = 0x488, LoaderCount = 0x6EE8, LoaderProgress = 0x4D8, LoaderNames = 0x14E8, LoaderNameSize = 0x40;
const DWORD GlobalsInfo = 0x24, GlobalsSlots = 0x77E4;
const DWORD InfoTeams = 0x450, InfoTeamSize = 0xBB8, InfoTeamName = 0x6, TeamNameSize = 17;
const DWORD EntityGlobals = 0x2C, EntityKind = 0x20, WormTeam = 0xFC, WormIndex = 0x100;
const int KindWorm = 0x12;
const int MaxTeams = 6, MaxWorms = 8, Lines = 60;
//Speech slots start at 127 and WormForge's own sounds at 451, so this many files fit between them.
const DWORD FirstSlot = 127, MaxFiles = 324;
const DWORD SlotMask = 0xFFFF;
//WA builds a line's path in 256 bytes and keeps 63 of its key.
const size_t MaxDir = 200;

struct FLine { int Id; const char* Name; };
//Names for several of WA's lines at once.
struct FGroup { const char* Key; int First, Last; };
const FGroup Groups[] = {{"jump", 25, 26}, {"oof", 35, 37}, {"ooff", 35, 37}, {"ow", 38, 40}};
//A sound file loaded for this match and its slot.
struct FLoaded { std::wstring Path; WORD Slot; };
typedef std::vector<WORD> FSlots;

Teams::FLog Logf = nullptr;
wchar_t GameDir[MAX_PATH] = L"";
DWORD Delta = 0;
DWORD BankLoaderAt = 0, LineLoaderAt = 0;
void* NextQueueLocal = nullptr;
void* NextQueueWorm = nullptr;
std::vector<Teams::FTeam> Folders;
std::vector<FLoaded> Files;
//What to pick from for each line: a team's lists, and each worm's own.
FSlots TeamLines[MaxTeams][Lines];
FSlots WormLines[MaxTeams][MaxWorms][Lines];
bool bAny = false, bFull = false;
//Teams made from a folder: their worms say only what the config gives them.
bool bFolder[MaxTeams];
//Worms that say the team's line where they have none of their own.
bool bTeamVoice[MaxTeams][MaxWorms];
//The slots WA's own loader gave a team that falls back on the game's voice, 0 elsewhere.
WORD GameLines[MaxTeams][Lines];
DWORD Seed = 0x2545F491;
//Set for one sound: the worm that says the line about to be queued.
void* Speaker = nullptr;
DWORD PlayLocalAt = 0, ReactionReturn = 0;
//Swaps logged a match, to see that the lists are used.
const int LoggedSwaps = 24;
int SwapLogLeft = 0, CrossLogLeft = 0;

template <typename T> T& Field(void* Object, DWORD Offset) { return *reinterpret_cast<T*>(static_cast<BYTE*>(Object) + Offset); }

std::string Ansi(const std::wstring& Text) {
    std::string Out(WideCharToMultiByte(CP_ACP, 0, Text.c_str(), static_cast<int>(Text.size()), nullptr, 0, nullptr, nullptr), '\0');
    if (!Out.empty()) WideCharToMultiByte(CP_ACP, 0, Text.c_str(), static_cast<int>(Text.size()), &Out[0], static_cast<int>(Out.size()), nullptr, nullptr);
    return Out;
}

__declspec(naked) void __stdcall CallBank(void*, int, const char*, const char*) {
    __asm {
        push ebp
        mov ebp, esp
        push dword ptr [ebp + 20]
        push dword ptr [ebp + 16]
        push dword ptr [ebp + 12]
        mov eax, [ebp + 8]
        call dword ptr [BankLoaderAt]
        pop ebp
        ret 16
    }
}

__declspec(naked) int __stdcall CallLine(void*, int, int, const char*, const char*) {
    __asm {
        push ebp
        mov ebp, esp
        push esi
        mov esi, [ebp + 8]
        push dword ptr [ebp + 24]
        push dword ptr [ebp + 20]
        push dword ptr [ebp + 16]
        push dword ptr [ebp + 12]
        call dword ptr [LineLoaderAt]
        pop esi
        pop ebp
        ret 20
    }
}

DWORD* SlotTable(void* Globals, int Team) { return &Field<DWORD>(Globals, GlobalsSlots) + Team * Lines; }

//Loads a sound file as WA loads a line, without leaving it in a team's table; 0 when it cannot be loaded.
WORD LoadFile(void* Loader, int Team, const std::wstring& Path) {
    for (const FLoaded& File : Files)
        if (_wcsicmp(File.Path.c_str(), Path.c_str()) == 0) return File.Slot;
    std::string Name = Ansi(Path);
    if (Name.size() >= MAX_PATH - 8) return 0;
    if (Field<DWORD>(Loader, LoaderCount) >= MaxFiles) {
        if (!bFull) Logf("no sound slots left: %s and what follows are not loaded", Name.c_str());
        bFull = true;
        return 0;
    }
    char Key[32];
    snprintf(Key, sizeof(Key), "wkSkin%u", static_cast<unsigned>(Files.size()));
    //Row 0 of the table is no line: the loader's entry goes there and is put back.
    DWORD* Table = SlotTable(Field<void*>(Loader, LoaderGlobals), Team);
    DWORD Before = Table[0];
    WORD Slot = CallLine(Loader, Team, 0, Key, Name.c_str()) ? static_cast<WORD>(Table[0]) : 0;
    Table[0] = Before;
    if (!Slot) Logf("%s could not be loaded as a sound", Name.c_str());
    Files.push_back({Path, Slot});
    return Slot;
}

std::string Plain(const char* Text) {
    std::string Out;
    for (; *Text; ++Text)
        if (isalnum(static_cast<unsigned char>(*Text))) Out += static_cast<char>(tolower(static_cast<unsigned char>(*Text)));
    return Out;
}

//The lines a name in a voice stands for: one of WA's line names (case, spaces and hyphens aside) or a group of them.
std::vector<int> LinesOf(const std::string& Key) {
    std::vector<int> Out;
    std::string Name = Plain(Key.c_str());
    for (const FGroup& Group : Groups)
        if (Name == Group.Key)
            for (int Id = Group.First; Id <= Group.Last; ++Id) Out.push_back(Id);
    for (const FLine* Line = reinterpret_cast<const FLine*>(LineTable + Delta); Out.empty() && Line->Name; ++Line)
        if (Line->Id > 0 && Line->Id < Lines && Name == Plain(Line->Name)) Out.push_back(Line->Id);
    return Out;
}

//Puts a voice's lists into Into (one entry per line); a bank's files go in first when bBank, so lists replace them. Returns the lines set.
int LoadVoice(void* Loader, int Team, const Teams::FVoice& Voice, bool bBank, FSlots* Into, const char* Owner) {
    bool bSet[Lines] = {};
    if (bBank && !Voice.Bank.empty())
        for (const FLine* Line = reinterpret_cast<const FLine*>(LineTable + Delta); Line->Name; ++Line) {
            if (Line->Id <= 0 || Line->Id >= Lines || bSet[Line->Id]) continue;
            std::wstring Path = Voice.Bank + L"\\" + std::wstring(Line->Name, Line->Name + strlen(Line->Name)) + L".wav";
            if (GetFileAttributesW(Path.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
            if (WORD Slot = LoadFile(Loader, Team, Path)) {
                Into[Line->Id] = {Slot};
                bSet[Line->Id] = true;
            }
        }
    for (const Teams::FVoiceLine& Line : Voice.Lines) {
        std::vector<int> Ids = LinesOf(Line.Key);
        if (Ids.empty()) Logf("%s: \"%s\" is not a line or group name", Owner, Line.Key.c_str());
        FSlots Slots;
        for (const std::wstring& File : Line.Files)
            if (WORD Slot = Ids.empty() ? 0 : LoadFile(Loader, Team, File)) Slots.push_back(Slot);
        for (int Id : Ids)
            if (!Slots.empty()) {
                Into[Id] = Slots;
                bSet[Id] = true;
            }
    }
    int Count = 0;
    for (bool bLine : bSet) Count += bLine;
    return Count;
}

//WA's call: the folder its banks are in and the bank's name.
void __stdcall LoadBank(void* Loader, int Team, const char* Dir, const char* Name) {
    if (Team == 0) {
        Folders = Teams::Read(GameDir, Logf);
        Files.clear();
        for (FSlots& Line : reinterpret_cast<FSlots(&)[MaxTeams * Lines]>(TeamLines)) Line.clear();
        for (FSlots& Line : reinterpret_cast<FSlots(&)[MaxTeams * MaxWorms * Lines]>(WormLines)) Line.clear();
        bAny = bFull = false;
        memset(bFolder, 0, sizeof(bFolder));
        memset(bTeamVoice, 0, sizeof(bTeamVoice));
        memset(GameLines, 0, sizeof(GameLines));
        SwapLogLeft = CrossLogLeft = LoggedSwaps;
    }
    void* Globals = Field<void*>(Loader, LoaderGlobals);
    char TeamName[TeamNameSize + 1] = {};
    memcpy(TeamName, Field<BYTE*>(Globals, GlobalsInfo) + InfoTeams + Team * InfoTeamSize + InfoTeamName, TeamNameSize);
    const Teams::FTeam* Folder = nullptr;
    if (Team >= 0 && Team < MaxTeams)
        for (const Teams::FTeam& Each : Folders)
            if (_stricmp(Each.Name.c_str(), TeamName) == 0) Folder = &Each;
    //A folder's team says only what its config gives it: WA's loader runs for it only when it asks for the game's voice.
    if (Folder && !Folder->bGameVoice) Logf("team %d \"%s\": lines its config does not set are silent", Team + 1, TeamName);
    else {
        DWORD Before = Field<DWORD>(Loader, LoaderCount);
        CallBank(Loader, Team, Dir, Name);
        Logf("team %d \"%s\": WA's voice %s, %u files loaded", Team + 1, TeamName, Name, static_cast<unsigned>(Field<DWORD>(Loader, LoaderCount) - Before));
    }
    if (!Folder) return;
    bFolder[Team] = bAny = true;
    DWORD* Table = SlotTable(Globals, Team);
    for (int Line = 1; Line < Lines; ++Line) GameLines[Team][Line] = static_cast<WORD>(Table[Line]);
    //The loading bar counts files; ours are not in its total.
    int Progress = Field<int>(Loader, LoaderProgress);
    char Owner[64];
    snprintf(Owner, sizeof(Owner), "team %d", Team + 1);
    int Count = LoadVoice(Loader, Team, Folder->Voice, true, TeamLines[Team], Owner);
    //WA's table gets the first file of each list, so the line counts as there and is found again when played.
    for (int Line = 1; Line < Lines; ++Line)
        if (!TeamLines[Team][Line].empty()) Table[Line] = TeamLines[Team][Line][0];
    Logf("%s: %d lines from team.json%s", Owner, Count, Folder->bGameVoice ? ", the rest in the game's voice" : "");
    for (size_t W = 0; W < Folder->Worms.size() && W < static_cast<size_t>(MaxWorms); ++W) {
        const Teams::FWorm& Worm = Folder->Worms[W];
        bTeamVoice[Team][W] = Worm.bTeamVoice;
        snprintf(Owner, sizeof(Owner), "team %d worm %u", Team + 1, static_cast<unsigned>(W + 1));
        Count = LoadVoice(Loader, Team, Worm.Voice, true, WormLines[Team][W], Owner);
        Logf("%s: %d lines of its own, the rest %s", Owner, Count, Worm.bTeamVoice ? "as the team" : "silent");
        //A line the team has nothing for needs a slot in WA's table to be spoken at all: this worm's file marks it.
        for (int Line = 1; Line < Lines; ++Line)
            if (!Table[Line] && !WormLines[Team][W][Line].empty()) Table[Line] = WormLines[Team][W][Line][0];
    }
    Field<int>(Loader, LoaderProgress) = Progress;
}

__declspec(naked) void BankStub() {
    __asm {
        push ebp
        mov ebp, esp
        push dword ptr [ebp + 16]
        push dword ptr [ebp + 12]
        push dword ptr [ebp + 8]
        push eax
        call LoadBank
        pop ebp
        ret 12
    }
}

//One of a list's slots; which file is heard is no part of the simulation, so this does not use the game's random numbers.
WORD PickFrom(const FSlots& From) {
    Seed = Seed * 1664525 + 1013904223;
    return From[(Seed >> 16) % From.size()];
}

//What a worm of a folder's team says for a line: one of its own files, else (when it falls back on the team) the team's or the game's, else 0.
WORD LineFor(int Team, int Worm, int Line, const char*& Whose) {
    const FSlots& Mine = WormLines[Team][Worm][Line];
    const FSlots& Ours = TeamLines[Team][Line];
    if (!Mine.empty()) return Whose = "its own", PickFrom(Mine);
    if (!bTeamVoice[Team][Worm]) return 0;
    if (!Ours.empty()) return Whose = "the team's", PickFrom(Ours);
    if (GameLines[Team][Line]) return Whose = "the game's", GameLines[Team][Line];
    return 0;
}

//A line about to be played becomes what the config gives the worm that says it.
//The entity the sound is played at is that worm, except for reactions (0x50B110: the nearest worm to something speaks, see Speaker)
//and whatever else plays a team's line at another team's worm: there the team is found by its table and only team lines are used.
void __cdecl Swap(void* Entity, DWORD* Sound) {
    void* Worm = Speaker ? Speaker : Entity;
    bool bReaction = Speaker && Speaker != Entity;
    Speaker = nullptr;
    if (!bAny || !Worm || !Entity || (*Sound & SlotMask) < FirstSlot) return;
    void* Globals = Field<void*>(Entity, EntityGlobals);
    if (!Globals) return;
    DWORD Slot = *Sound & SlotMask, Team = 0, Index = 0;
    if (Field<int>(Worm, EntityKind) == KindWorm) Team = Field<DWORD>(Worm, WormTeam), Index = Field<DWORD>(Worm, WormIndex);
    bool bWorm = Team >= 1 && Team <= MaxTeams && Index >= 1 && Index <= MaxWorms;
    WORD To = 0;
    int Said = 0;
    const char* Whose = "silent";
    if (bWorm) {
        const DWORD* Table = SlotTable(Globals, Team - 1);
        for (int Line = 1; Line < Lines && !To; ++Line)
            if (Table[Line] == Slot) {
                Said = Line;
                if (bFolder[Team - 1]) To = LineFor(Team - 1, Index - 1, Line, Whose);
            }
        if (Said && !bFolder[Team - 1]) return;
    }
    //Not a line of the worm's own team: the line of some other team, spoken by nobody we know.
    for (int Other = 0; Other < MaxTeams && !Said; ++Other) {
        if (!bFolder[Other]) continue;
        const DWORD* Table = SlotTable(Globals, Other);
        for (int Line = 1; Line < Lines && !To; ++Line)
            if (Table[Line] == Slot) {
                Said = Line;
                Team = Other + 1;
                Index = 0;
                bReaction = true;
                if (!TeamLines[Other][Line].empty()) To = PickFrom(TeamLines[Other][Line]), Whose = "the team's";
                else if (GameLines[Other][Line]) To = GameLines[Other][Line], Whose = "the game's";
            }
    }
    if (!Said) return;
    *Sound = (*Sound & ~SlotMask) | To;
    if (bReaction && CrossLogLeft > 0 && CrossLogLeft--) Logf("team %u worm %u, line %d: %s (played at another entity)", Team, Index, Said, Whose);
    else if (SwapLogLeft > 0 && SwapLogLeft--) Logf("team %u worm %u, line %d: %s", Team, Index, Said, Whose);
}

//The reaction routine's call to play its line: the worm that speaks is its local at esp+0x18, not the entity the sound is played at.
__declspec(naked) void ReactionStub() {
    __asm {
        mov edx, [esp + 0x24]
        mov Speaker, edx
        pop edx
        mov ReactionReturn, edx
        call dword ptr [PlayLocalAt]
        mov dword ptr [Speaker], 0
        jmp dword ptr [ReactionReturn]
    }
}

__declspec(naked) void QueueLocalStub() {
    __asm {
        pushad
        lea eax, [esp + 0x24]
        push eax
        push ecx
        call Swap
        add esp, 8
        popad
        jmp dword ptr [NextQueueLocal]
    }
}

__declspec(naked) void QueueWormStub() {
    __asm {
        pushad
        lea edx, [esp + 0x24]
        push edx
        push eax
        call Swap
        add esp, 8
        popad
        jmp dword ptr [NextQueueWorm]
    }
}

bool Write(void* At, const void* Bytes, size_t Size) {
    DWORD Old = 0, Ignored = 0;
    if (!VirtualProtect(At, Size, PAGE_EXECUTE_READWRITE, &Old)) return false;
    memcpy(At, Bytes, Size);
    VirtualProtect(At, Size, Old, &Ignored);
    FlushInstructionCache(GetCurrentProcess(), At, Size);
    return true;
}

//Sends a routine's entry to Stub; the bytes it starts with (no relative ones among them) run from a copy that jumps back in.
void* Detour(DWORD Address, const BYTE* Expected, size_t Size, void* Stub) {
    BYTE* At = reinterpret_cast<BYTE*>(Address + Delta);
    if (memcmp(At, Expected, Size) != 0) return nullptr;
    BYTE* Copy = static_cast<BYTE*>(VirtualAlloc(nullptr, Size + 5, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!Copy) return nullptr;
    memcpy(Copy, At, Size);
    Copy[Size] = 0xE9;
    DWORD Back = static_cast<DWORD>((At + Size) - (Copy + Size + 5));
    memcpy(Copy + Size + 1, &Back, 4);
    BYTE Jump[16];
    memset(Jump, 0x90, sizeof(Jump));
    Jump[0] = 0xE9;
    DWORD To = static_cast<DWORD>(static_cast<BYTE*>(Stub) - (At + 5));
    memcpy(Jump + 1, &To, 4);
    return Write(At, Jump, Size) ? Copy : nullptr;
}
}

void Install(const wchar_t* Dir, Teams::FLog Log) {
    Logf = Log;
    wcscpy_s(GameDir, Dir);
    Delta = reinterpret_cast<DWORD>(GetModuleHandleA(nullptr)) - ImageBase;
    BankLoaderAt = BankLoader + Delta;
    LineLoaderAt = LineLoader + Delta;
    BYTE* Call = reinterpret_cast<BYTE*>(BankCall + Delta);
    DWORD Target = 0;
    memcpy(&Target, Call + 1, 4);
    if (Call[0] != 0xE8 || reinterpret_cast<DWORD>(Call) + 5 + Target != BankLoaderAt) return Log("voices: the speech loader is not where WA 3.8.1 has it; WA's voices are used");
    DWORD To = reinterpret_cast<DWORD>(&BankStub) - (reinterpret_cast<DWORD>(Call) + 5);
    if (!Write(Call + 1, &To, 4)) return Log("voices: the speech loader could not be hooked");
    NextQueueLocal = Detour(QueueLocal, QueueLocalBytes, sizeof(QueueLocalBytes), &QueueLocalStub);
    NextQueueWorm = Detour(QueueWorm, QueueWormBytes, sizeof(QueueWormBytes), &QueueWormStub);
    PlayLocalAt = PlayLocal + Delta;
    BYTE* Reaction = reinterpret_cast<BYTE*>(ReactionCall + Delta);
    memcpy(&Target, Reaction + 1, 4);
    if (NextQueueLocal && Reaction[0] == 0xE8 && reinterpret_cast<DWORD>(Reaction) + 5 + Target == PlayLocalAt) {
        To = reinterpret_cast<DWORD>(&ReactionStub) - (reinterpret_cast<DWORD>(Reaction) + 5);
        Write(Reaction + 1, &To, 4);
    }
    Log("voices: speech loader hooked, worm voices %s", NextQueueLocal && NextQueueWorm ? "hooked" : "not hooked (the sound queue is not where WA 3.8.1 has it)");
}
}
