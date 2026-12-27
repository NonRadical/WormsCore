//Teams built from folders, and the team list WA is given in place of its own.
//WA keeps its teams in User\Teams\WG.WGT: an 11 byte header ("WGT", 0, version 4, team count, 5 more bytes) and 2032 bytes a team,
//starting with the team's name (17 bytes), its 8 worm names (17 each) and the computer level (1 byte, 0 = a player's team).
//That file is never changed: every file call WA makes for it (and its backups) is sent to a copy under wkSkin\teams,
//written at each start from the team folders with one record of the real file as the pattern for all other fields.
#include "teams.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstring>
#include "../../common/settings.h"

namespace Teams {
namespace {
const size_t HeaderSize = 11, RecordSize = 2032, NameSize = 17, WormCount = 8, CpuOffset = NameSize * (1 + WormCount);
const BYTE FileVersion = 4;
const size_t CountOffset = 5, VersionOffset = 4;
const size_t MaxTeams = 255;
//Redirected file calls logged, so the log shows what WA does with its team file.
const int LoggedCalls = 40;

FLog Logf = nullptr;
char OurDirA[MAX_PATH] = "";
wchar_t OurDirW[MAX_PATH] = L"";
int LogLeft = LoggedCalls;

std::string ReadText(const std::wstring& Path) {
    std::string Text;
    FILE* F = nullptr;
    if (_wfopen_s(&F, Path.c_str(), L"rb") != 0 || !F) return Text;
    char Buffer[4096];
    for (size_t Got; (Got = fread(Buffer, 1, sizeof(Buffer), F)) > 0;) Text.append(Buffer, Got);
    fclose(F);
    if (Text.compare(0, 3, "\xEF\xBB\xBF") == 0) Text.erase(0, 3);
    return Text;
}

std::wstring Wide(const std::string& Utf8) {
    std::wstring Out(MultiByteToWideChar(CP_UTF8, 0, Utf8.c_str(), static_cast<int>(Utf8.size()), nullptr, 0), L'\0');
    if (!Out.empty()) MultiByteToWideChar(CP_UTF8, 0, Utf8.c_str(), static_cast<int>(Utf8.size()), &Out[0], static_cast<int>(Out.size()));
    return Out;
}

//The game keeps names in its own one byte character set, close to code page 1252, 16 characters at most.
std::string GameText(const std::string& Utf8) {
    std::wstring Text = Wide(Utf8);
    std::string Out(WideCharToMultiByte(1252, 0, Text.c_str(), static_cast<int>(Text.size()), nullptr, 0, nullptr, nullptr), '\0');
    if (!Out.empty()) WideCharToMultiByte(1252, 0, Text.c_str(), static_cast<int>(Text.size()), &Out[0], static_cast<int>(Out.size()), nullptr, nullptr);
    if (Out.size() > NameSize - 1) Out.resize(NameSize - 1);
    return Out;
}

//The text of the JSON string at P (plain escapes only), empty when P is not at one.
std::string JsonString(const char* P) {
    std::string Out;
    if (!P || *P != '"') return Out;
    for (++P; *P && *P != '"'; ++P) {
        if (*P == '\\' && P[1]) ++P;
        Out += *P;
    }
    return Out;
}

//The member's value in the object at P, null when P is no object or has no such member.
const char* Member(const char* P, const char* Name) {
    P = P ? WkSettings::SkipSpace(P) : nullptr;
    return P && *P == '{' ? WkSettings::FindMember(P, Name) : nullptr;
}

bool ReadBytes(const wchar_t* Path, std::vector<BYTE>& Data) {
    HANDLE File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (File == INVALID_HANDLE_VALUE) return false;
    DWORD Size = GetFileSize(File, nullptr), Got = 0;
    Data.resize(Size);
    bool bRead = Size == 0 || (::ReadFile(File, Data.data(), Size, &Got, nullptr) && Got == Size);
    CloseHandle(File);
    return bRead;
}

//The folder a bank's name stands for: one in the team's assets\voices, else a speech bank of the game's; empty when there is none.
std::wstring VoiceDir(const wchar_t* GameDir, const std::wstring& Folder, const std::string& Name, const wchar_t* Owner, FLog Log) {
    if (Name.empty() || Name.find_first_of("\\/:") != std::string::npos) return L"";
    std::wstring Voice = Wide(Name);
    for (const std::wstring& Dir : {Folder + L"assets\\voices\\" + Voice, Folder + L"assets\\voice\\" + Voice, std::wstring(GameDir) + L"\\User\\Speech\\" + Voice, std::wstring(GameDir) + L"\\DATA\\User\\Speech\\" + Voice}) {
        DWORD Attributes = GetFileAttributesW(Dir.c_str());
        if (Attributes != INVALID_FILE_ATTRIBUTES && (Attributes & FILE_ATTRIBUTE_DIRECTORY)) return Dir;
    }
    Log("%ls: no voice bank \"%s\" in assets\\voices or the game's speech folders", Owner, Name.c_str());
    return L"";
}

//A sound file named in a voice: a path below the team's assets\voices, .wav added when it has no extension; empty when it is not there.
std::wstring VoiceFile(const std::wstring& Folder, const std::string& Name, const wchar_t* Owner, FLog Log) {
    if (Name.empty() || Name.find(':') != std::string::npos || Name.find("..") != std::string::npos || Name[0] == '\\' || Name[0] == '/') return L"";
    std::wstring File = Wide(Name);
    for (wchar_t& C : File)
        if (C == L'/') C = L'\\';
    size_t Slash = File.find_last_of(L'\\');
    if (File.find(L'.', Slash == std::wstring::npos ? 0 : Slash) == std::wstring::npos) File += L".wav";
    //The folder may be named voices or voice.
    for (const wchar_t* Sub : {L"assets\\voices\\", L"assets\\voice\\"}) {
        std::wstring Path = Folder + Sub + File;
        DWORD Attributes = GetFileAttributesW(Path.c_str());
        if (Attributes != INVALID_FILE_ATTRIBUTES && !(Attributes & FILE_ATTRIBUTE_DIRECTORY)) return Path;
    }
    Log("%ls: no sound file \"%s\" in assets\\voices", Owner, Name.c_str());
    return L"";
}

//A setting that is on: true or a number other than 0.
bool Flag(const char* P) {
    P = P ? WkSettings::SkipSpace(P) : nullptr;
    return P && (*P == 't' || atoi(P) != 0);
}

//A setting given beside "voice" or inside it.
bool VoiceFlag(const char* Object, const char* Name) {
    return Flag(Member(Object, Name)) || Flag(Member(Member(Object, "voice"), Name));
}

//A "voice" value: a bank's name, or an object with an optional "bank" and a file or list of files per line name.
FVoice ReadVoice(const wchar_t* GameDir, const std::wstring& Folder, const char* P, const wchar_t* Owner, FLog Log) {
    FVoice Voice;
    P = P ? WkSettings::SkipSpace(P) : nullptr;
    if (P && *P == '"') Voice.Bank = VoiceDir(GameDir, Folder, JsonString(P), Owner, Log);
    if (!P || *P != '{') return Voice;
    for (P = WkSettings::SkipSpace(P + 1); P && *P == '"';) {
        FVoiceLine Line = {JsonString(P), {}};
        P = WkSettings::SkipString(P);
        P = P ? WkSettings::SkipSpace(P) : nullptr;
        if (!P || *P != ':') break;
        const char* Value = WkSettings::SkipSpace(P + 1);
        if (_stricmp(Line.Key.c_str(), "bank") == 0) Voice.Bank = VoiceDir(GameDir, Folder, JsonString(Value), Owner, Log);
        else if (_strnicmp(Line.Key.c_str(), "fallback_", 9) != 0) {
            const char* Item = *Value == '[' ? WkSettings::SkipSpace(Value + 1) : Value;
            while (Item && *Item == '"') {
                std::wstring File = VoiceFile(Folder, JsonString(Item), Owner, Log);
                if (!File.empty()) Line.Files.push_back(File);
                if (*Value != '[') break;
                Item = WkSettings::SkipString(Item);
                Item = Item ? WkSettings::SkipSpace(Item) : nullptr;
                if (Item && *Item == ',') Item = WkSettings::SkipSpace(Item + 1);
            }
            if (!Line.Files.empty()) Voice.Lines.push_back(Line);
        }
        P = WkSettings::SkipValue(Value);
        P = P ? WkSettings::SkipSpace(P) : nullptr;
        if (P && *P == ',') P = WkSettings::SkipSpace(P + 1);
    }
    return Voice;
}

void PutName(BYTE* To, const std::string& Name) {
    memset(To, 0, NameSize);
    memcpy(To, Name.data(), Name.size() < NameSize - 1 ? Name.size() : NameSize - 1);
}

//Writes our team file from the folders; false when there is nothing to show or WA's own file cannot serve as the pattern.
bool WriteList(const wchar_t* GameDir, const std::vector<FTeam>& Folders) {
    if (Folders.empty()) {
        Logf("no team folders: WA keeps its own team list");
        return false;
    }
    std::vector<BYTE> Real;
    std::wstring RealPath = std::wstring(GameDir) + L"\\User\\Teams\\WG.WGT";
    bool bKnown = ReadBytes(RealPath.c_str(), Real) && Real.size() >= HeaderSize + RecordSize && memcmp(Real.data(), "WGT", 4) == 0
        && Real[VersionOffset] == FileVersion && Real.size() == HeaderSize + Real[CountOffset] * RecordSize;
    if (!bKnown) {
        Logf("WA's team file is missing or not in the layout this module knows: WA keeps its own team list");
        return false;
    }
    //The first player's team of the real file gives every field the folders do not set yet (flag, grave, voice, records).
    const BYTE* Pattern = Real.data() + HeaderSize;
    for (size_t I = 0; I < Real[CountOffset]; ++I)
        if (Real[HeaderSize + I * RecordSize + CpuOffset] == 0) {
            Pattern = Real.data() + HeaderSize + I * RecordSize;
            break;
        }
    size_t Count = Folders.size() < MaxTeams ? Folders.size() : MaxTeams;
    std::vector<BYTE> Out(Real.begin(), Real.begin() + HeaderSize);
    Out[CountOffset] = static_cast<BYTE>(Count);
    for (size_t I = 0; I < Count; ++I) {
        const FTeam& Team = Folders[I];
        size_t At = Out.size();
        Out.insert(Out.end(), Pattern, Pattern + RecordSize);
        PutName(&Out[At], Team.Name);
        for (size_t W = 0; W < WormCount; ++W) {
            char Default[NameSize];
            snprintf(Default, sizeof(Default), "Worm %u", static_cast<unsigned>(W + 1));
            PutName(&Out[At + NameSize * (1 + W)], W < Team.Worms.size() && !Team.Worms[W].Name.empty() ? Team.Worms[W].Name : std::string(Default));
        }
        Out[At + CpuOffset] = static_cast<BYTE>(Team.Cpu);
    }
    CreateDirectoryW((std::wstring(GameDir) + L"\\wkSkin").c_str(), nullptr);
    CreateDirectoryW(OurDirW, nullptr);
    //Backups WA made of an earlier list would be offered back by WA when the list changes; they go with it.
    for (const wchar_t* Name : {L"\\WG.WGT", L"\\WG.backup-current.WGT", L"\\WG.backup-previous.WGT"}) DeleteFileW((std::wstring(OurDirW) + Name).c_str());
    HANDLE File = CreateFileW((std::wstring(OurDirW) + L"\\WG.WGT").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (File == INVALID_HANDLE_VALUE) {
        Logf("our team file could not be written: WA keeps its own team list");
        return false;
    }
    DWORD Put = 0;
    bool bPut = WriteFile(File, Out.data(), static_cast<DWORD>(Out.size()), &Put, nullptr) && Put == Out.size();
    CloseHandle(File);
    Logf("team list: %u teams from folders in place of WA's %u", static_cast<unsigned>(Count), static_cast<unsigned>(Real[CountOffset]));
    return bPut;
}

//WA's team file and its backups: any file WG*.WGT in a folder User\Teams.
template <typename TChar> const TChar* TeamFileName(const TChar* Path) {
    if (!Path) return nullptr;
    const TChar* Name = Path;
    for (const TChar* P = Path; *P; ++P)
        if (*P == '\\' || *P == '/') Name = P + 1;
    size_t Length = 0;
    while (Name[Length]) ++Length;
    auto Lower = [](TChar C) { return C >= 'A' && C <= 'Z' ? static_cast<TChar>(C + 32) : C; };
    auto Same = [&](const TChar* A, const char* B, size_t Count) {
        for (size_t I = 0; I < Count; ++I)
            if (Lower(A[I]) != static_cast<TChar>(B[I])) return false;
        return true;
    };
    const char Folder[] = "user\\teams\\";
    size_t FolderLength = sizeof(Folder) - 1, Before = static_cast<size_t>(Name - Path);
    if (Length < 6 || !Same(Name, "wg", 2) || !Same(Name + Length - 4, ".wgt", 4) || Before < FolderLength) return nullptr;
    for (size_t I = 0; I < FolderLength; ++I) {
        TChar C = Lower(*(Name - FolderLength + I));
        if ((C == '/' ? '\\' : C) != static_cast<TChar>(Folder[I])) return nullptr;
    }
    return Name;
}

const char* Ours(const char* Path, char* Buffer, const char* Call) {
    const char* Name = TeamFileName(Path);
    if (!Name) return Path;
    snprintf(Buffer, MAX_PATH, "%s\\%s", OurDirA, Name);
    if (LogLeft > 0 && LogLeft--) Logf("%s %s -> wkSkin\\teams", Call, Name);
    return Buffer;
}

const wchar_t* Ours(const wchar_t* Path, wchar_t* Buffer, const char* Call) {
    const wchar_t* Name = TeamFileName(Path);
    if (!Name) return Path;
    swprintf_s(Buffer, MAX_PATH, L"%s\\%s", OurDirW, Name);
    if (LogLeft > 0 && LogLeft--) Logf("%s %ls -> wkSkin\\teams", Call, Name);
    return Buffer;
}

HANDLE (WINAPI* NextCreateFileA)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE) = nullptr;
HANDLE (WINAPI* NextCreateFileW)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE) = nullptr;
BOOL (WINAPI* NextCopyFileA)(LPCSTR, LPCSTR, BOOL) = nullptr;
BOOL (WINAPI* NextCopyFileW)(LPCWSTR, LPCWSTR, BOOL) = nullptr;
BOOL (WINAPI* NextMoveFileA)(LPCSTR, LPCSTR) = nullptr;
BOOL (WINAPI* NextMoveFileW)(LPCWSTR, LPCWSTR) = nullptr;
BOOL (WINAPI* NextMoveFileExA)(LPCSTR, LPCSTR, DWORD) = nullptr;
BOOL (WINAPI* NextMoveFileExW)(LPCWSTR, LPCWSTR, DWORD) = nullptr;
BOOL (WINAPI* NextDeleteFileA)(LPCSTR) = nullptr;
BOOL (WINAPI* NextDeleteFileW)(LPCWSTR) = nullptr;
DWORD (WINAPI* NextGetFileAttributesA)(LPCSTR) = nullptr;
DWORD (WINAPI* NextGetFileAttributesW)(LPCWSTR) = nullptr;
BOOL (WINAPI* NextSetFileAttributesA)(LPCSTR, DWORD) = nullptr;
BOOL (WINAPI* NextSetFileAttributesW)(LPCWSTR, DWORD) = nullptr;
HANDLE (WINAPI* NextFindFirstFileA)(LPCSTR, LPWIN32_FIND_DATAA) = nullptr;
HANDLE (WINAPI* NextFindFirstFileW)(LPCWSTR, LPWIN32_FIND_DATAW) = nullptr;

HANDLE WINAPI HookCreateFileA(LPCSTR Name, DWORD Access, DWORD Share, LPSECURITY_ATTRIBUTES Security, DWORD How, DWORD Flags, HANDLE Template) {
    char Buffer[MAX_PATH];
    return NextCreateFileA(Ours(Name, Buffer, "open"), Access, Share, Security, How, Flags, Template);
}
HANDLE WINAPI HookCreateFileW(LPCWSTR Name, DWORD Access, DWORD Share, LPSECURITY_ATTRIBUTES Security, DWORD How, DWORD Flags, HANDLE Template) {
    wchar_t Buffer[MAX_PATH];
    return NextCreateFileW(Ours(Name, Buffer, "open"), Access, Share, Security, How, Flags, Template);
}
BOOL WINAPI HookCopyFileA(LPCSTR From, LPCSTR To, BOOL bFailIfThere) {
    char A[MAX_PATH], B[MAX_PATH];
    return NextCopyFileA(Ours(From, A, "copy from"), Ours(To, B, "copy to"), bFailIfThere);
}
BOOL WINAPI HookCopyFileW(LPCWSTR From, LPCWSTR To, BOOL bFailIfThere) {
    wchar_t A[MAX_PATH], B[MAX_PATH];
    return NextCopyFileW(Ours(From, A, "copy from"), Ours(To, B, "copy to"), bFailIfThere);
}
BOOL WINAPI HookMoveFileA(LPCSTR From, LPCSTR To) {
    char A[MAX_PATH], B[MAX_PATH];
    return NextMoveFileA(Ours(From, A, "move from"), Ours(To, B, "move to"));
}
BOOL WINAPI HookMoveFileW(LPCWSTR From, LPCWSTR To) {
    wchar_t A[MAX_PATH], B[MAX_PATH];
    return NextMoveFileW(Ours(From, A, "move from"), Ours(To, B, "move to"));
}
BOOL WINAPI HookMoveFileExA(LPCSTR From, LPCSTR To, DWORD Flags) {
    char A[MAX_PATH], B[MAX_PATH];
    return NextMoveFileExA(Ours(From, A, "move from"), Ours(To, B, "move to"), Flags);
}
BOOL WINAPI HookMoveFileExW(LPCWSTR From, LPCWSTR To, DWORD Flags) {
    wchar_t A[MAX_PATH], B[MAX_PATH];
    return NextMoveFileExW(Ours(From, A, "move from"), Ours(To, B, "move to"), Flags);
}
BOOL WINAPI HookDeleteFileA(LPCSTR Name) {
    char Buffer[MAX_PATH];
    return NextDeleteFileA(Ours(Name, Buffer, "delete"));
}
BOOL WINAPI HookDeleteFileW(LPCWSTR Name) {
    wchar_t Buffer[MAX_PATH];
    return NextDeleteFileW(Ours(Name, Buffer, "delete"));
}
DWORD WINAPI HookGetFileAttributesA(LPCSTR Name) {
    char Buffer[MAX_PATH];
    return NextGetFileAttributesA(Ours(Name, Buffer, "attributes of"));
}
DWORD WINAPI HookGetFileAttributesW(LPCWSTR Name) {
    wchar_t Buffer[MAX_PATH];
    return NextGetFileAttributesW(Ours(Name, Buffer, "attributes of"));
}
BOOL WINAPI HookSetFileAttributesA(LPCSTR Name, DWORD Attributes) {
    char Buffer[MAX_PATH];
    return NextSetFileAttributesA(Ours(Name, Buffer, "set attributes of"), Attributes);
}
BOOL WINAPI HookSetFileAttributesW(LPCWSTR Name, DWORD Attributes) {
    wchar_t Buffer[MAX_PATH];
    return NextSetFileAttributesW(Ours(Name, Buffer, "set attributes of"), Attributes);
}
HANDLE WINAPI HookFindFirstFileA(LPCSTR Name, LPWIN32_FIND_DATAA Found) {
    char Buffer[MAX_PATH];
    return NextFindFirstFileA(Ours(Name, Buffer, "find"), Found);
}
HANDLE WINAPI HookFindFirstFileW(LPCWSTR Name, LPWIN32_FIND_DATAW Found) {
    wchar_t Buffer[MAX_PATH];
    return NextFindFirstFileW(Ours(Name, Buffer, "find"), Found);
}

//Replaces one function in the module's import table; false when the module does not import it.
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
}

//A roster's stats add up to this share of the most its worms could have: they are scaled up or down alike to meet it. A stat not given starts here too.
const int StatBudgetPercent = 60;

//One stat of a "stats" object: 0 to 100, the budget's share when left out.
int Stat(const char* Stats, const char* Name) {
    const char* Value = Member(Stats, Name);
    int Number = Value ? atoi(Value) : StatBudgetPercent;
    return Number < 0 ? 0 : Number > 100 ? 100 : Number;
}

void NormalizeStats(FTeam& Team, const wchar_t* Folder, FLog Log) {
    std::vector<int*> Open;
    int Sum = 0;
    for (FWorm& Worm : Team.Worms) {
        for (int* Value : {&Worm.Stats.Int, &Worm.Stats.Str, &Worm.Stats.Agi}) {
            Open.push_back(Value);
            Sum += *Value;
        }
    }
    int Budget = static_cast<int>(Open.size()) * StatBudgetPercent, Left = Budget;
    if (Sum == Budget || Open.empty()) return;
    //Scaling up stops a stat at 100, and what it could not take goes to the others.
    for (;;) {
        int OpenSum = 0;
        for (int* Value : Open) OpenSum += *Value;
        size_t Over = Open.size();
        for (size_t I = 0; I < Open.size() && Over == Open.size(); ++I) {
            if (OpenSum > 0 && static_cast<long long>(*Open[I]) * Left > 100LL * OpenSum) Over = I;
        }
        if (Over < Open.size()) {
            *Open[Over] = 100;
            Left -= 100;
            Open.erase(Open.begin() + Over);
            continue;
        }
        int Count = static_cast<int>(Open.size());
        for (int* Value : Open) *Value = OpenSum > 0 ? (*Value * Left + OpenSum / 2) / OpenSum : Left / Count;
        break;
    }
    Log("team folder %ls: stats added up to %d, normalized to %d (%d%% of the most)", Folder, Sum, Budget, StatBudgetPercent);
}

std::vector<FTeam> Read(const wchar_t* GameDir, FLog Log) {
    std::vector<FTeam> Out;
    std::wstring Root = std::wstring(GameDir) + L"\\User\\Teams\\";
    WIN32_FIND_DATAW Found = {};
    HANDLE Search = FindFirstFileW((Root + L"*").c_str(), &Found);
    if (Search == INVALID_HANDLE_VALUE) return Out;
    do {
        if (!(Found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || Found.cFileName[0] == L'.') continue;
        FTeam Team;
        Team.Folder = Root + Found.cFileName + L"\\";
        std::string Manifest = ReadText(Team.Folder + L"team.json"), Roster = ReadText(Team.Folder + L"roster.json");
        Team.Name = GameText(JsonString(Member(Manifest.c_str(), "name")));
        if (Team.Name.empty()) {
            Log("team folder %ls: no team.json with a \"name\"; skipped", Found.cFileName);
            continue;
        }
        bool bTaken = false;
        for (const FTeam& Other : Out) bTaken = bTaken || _stricmp(Other.Name.c_str(), Team.Name.c_str()) == 0;
        if (bTaken) {
            Log("team folder %ls: another folder already has the name \"%s\"; skipped", Found.cFileName, Team.Name.c_str());
            continue;
        }
        const char* Cpu = Member(Manifest.c_str(), "cpu");
        Team.Cpu = Cpu ? atoi(Cpu) : 0;
        if (Team.Cpu < 0 || Team.Cpu > 5) Team.Cpu = 0;
        Team.bGameVoice = VoiceFlag(Manifest.c_str(), "fallback_to_game_voice");
        Team.Voice = ReadVoice(GameDir, Team.Folder, Member(Manifest.c_str(), "voice"), Found.cFileName, Log);
        const char* P = Member(Roster.c_str(), "worms");
        P = P && *P == '[' ? WkSettings::SkipSpace(P + 1) : nullptr;
        while (P && *P == '{' && Team.Worms.size() < WormCount) {
            FWorm Worm = {GameText(JsonString(Member(P, "name"))), L"", 1.0f, {}, VoiceFlag(P, "fallback_to_team_voice"), {}};
            const char* Stats = Member(P, "stats");
            Worm.Stats = {true, StatBudgetPercent, StatBudgetPercent, StatBudgetPercent};
            if (Stats && *Stats == '{') Worm.Stats = {true, Stat(Stats, "int"), Stat(Stats, "str"), Stat(Stats, "agi")};
            std::wstring Hat = Wide(JsonString(Member(P, "hat")));
            if (!Hat.empty()) Worm.Hat = Team.Folder + L"assets\\hats\\" + Hat + L".png";
            if (const char* Size = Member(P, "head_size")) {
                float Value = static_cast<float>(atof(Size));
                if (Value > 0.05f && Value < 20.0f) Worm.HeadSize = Value;
            }
            Worm.Voice = ReadVoice(GameDir, Team.Folder, Member(P, "voice"), Found.cFileName, Log);
            Team.Worms.push_back(Worm);
            P = WkSettings::SkipValue(P);
            P = P ? WkSettings::SkipSpace(P) : nullptr;
            if (P && *P == ',') P = WkSettings::SkipSpace(P + 1);
        }
        NormalizeStats(Team, Found.cFileName, Log);
        Log("team folder %ls: \"%s\", %u worms in the roster", Found.cFileName, Team.Name.c_str(), static_cast<unsigned>(Team.Worms.size()));
        Out.push_back(Team);
    } while (FindNextFileW(Search, &Found));
    FindClose(Search);
    return Out;
}

void Install(const wchar_t* GameDir, FLog Log) {
    Logf = Log;
    swprintf_s(OurDirW, L"%s\\wkSkin\\teams", GameDir);
    snprintf(OurDirA, sizeof(OurDirA), "%ls", OurDirW);
    if (!WriteList(GameDir, Read(GameDir, Log))) return;
    struct FImport { const char* Name; void* Hook; void** Next; };
    const FImport Imports[] = {
        {"CreateFileA", &HookCreateFileA, reinterpret_cast<void**>(&NextCreateFileA)}, {"CreateFileW", &HookCreateFileW, reinterpret_cast<void**>(&NextCreateFileW)},
        {"CopyFileA", &HookCopyFileA, reinterpret_cast<void**>(&NextCopyFileA)}, {"CopyFileW", &HookCopyFileW, reinterpret_cast<void**>(&NextCopyFileW)},
        {"MoveFileA", &HookMoveFileA, reinterpret_cast<void**>(&NextMoveFileA)}, {"MoveFileW", &HookMoveFileW, reinterpret_cast<void**>(&NextMoveFileW)},
        {"MoveFileExA", &HookMoveFileExA, reinterpret_cast<void**>(&NextMoveFileExA)}, {"MoveFileExW", &HookMoveFileExW, reinterpret_cast<void**>(&NextMoveFileExW)},
        {"DeleteFileA", &HookDeleteFileA, reinterpret_cast<void**>(&NextDeleteFileA)}, {"DeleteFileW", &HookDeleteFileW, reinterpret_cast<void**>(&NextDeleteFileW)},
        {"GetFileAttributesA", &HookGetFileAttributesA, reinterpret_cast<void**>(&NextGetFileAttributesA)}, {"GetFileAttributesW", &HookGetFileAttributesW, reinterpret_cast<void**>(&NextGetFileAttributesW)},
        {"SetFileAttributesA", &HookSetFileAttributesA, reinterpret_cast<void**>(&NextSetFileAttributesA)}, {"SetFileAttributesW", &HookSetFileAttributesW, reinterpret_cast<void**>(&NextSetFileAttributesW)},
        {"FindFirstFileA", &HookFindFirstFileA, reinterpret_cast<void**>(&NextFindFirstFileA)}, {"FindFirstFileW", &HookFindFirstFileW, reinterpret_cast<void**>(&NextFindFirstFileW)},
    };
    std::string Hooked;
    for (const FImport& Import : Imports)
        if (PatchImport(GetModuleHandleA(nullptr), "KERNEL32.dll", Import.Name, Import.Hook, Import.Next)) Hooked += std::string(" ") + Import.Name;
    Log("team file calls hooked:%s", Hooked.empty() ? " none" : Hooked.c_str());
}
}
