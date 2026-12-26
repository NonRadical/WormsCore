//Worm stats: read from the team folders' rosters (wkSkin's teams.cpp) and handed to Lua as ai.stats(worm).
#include "internal.h"
#include "game.h"
#include "../../wkSkin/src/teams.h"

#include <cstring>
#include <string>
#include <vector>

namespace {
const DWORD SetupInfo = 0x87D438, InfoTeams = 0x450, InfoTeamSize = 0xBB8, InfoTeamName = 0x6, TeamNameSize = 17;
const int MaxTeams = 6;

std::vector<Teams::FTeam> Folders;
bool bRead = false;

void Quiet(const char*, ...) {}

void ReadFolders() {
    bRead = true;
    wchar_t Dir[MAX_PATH] = L"";
    GetModuleFileNameW(nullptr, Dir, MAX_PATH);
    if (wchar_t* Slash = wcsrchr(Dir, L'\\')) *Slash = 0;
    Folders = Teams::Read(Dir, &Quiet);
    unsigned Count = 0;
    for (const Teams::FTeam& Team : Folders)
        for (const Teams::FWorm& Worm : Team.Worms) Count += Worm.Stats.bSet ? 1 : 0;
    Logf("stats: %u team folders, %u worms with stats", static_cast<unsigned>(Folders.size()), Count);
}

//ai.stats(worm): { int =, str =, agi = }, or nil for a worm whose roster gives none.
int AiStats(lua_State* L) {
    int X = 0, Y = 0;
    luaL_argcheck(L, ToPosition(L, 1, &X, &Y), 1, "expected a worm");
    lua_getfield(L, 1, "id");
    BYTE* Worm = WormById(static_cast<int>(lua_tointeger(L, -1)));
    FWormStats Stats;
    if (!Worm || !StatsOf(Worm, &Stats)) {
        lua_pushnil(L);
        return 1;
    }
    lua_createtable(L, 0, 3);
    lua_pushinteger(L, Stats.Int);
    lua_setfield(L, -2, "int");
    lua_pushinteger(L, Stats.Str);
    lua_setfield(L, -2, "str");
    lua_pushinteger(L, Stats.Agi);
    lua_setfield(L, -2, "agi");
    return 1;
}
}

void StatsReset() {
    bRead = false;
    Folders.clear();
}

bool StatsOf(BYTE* Worm, FWormStats* Out) {
    if (!bRead) ReadFolders();
    const int Team = Field<int>(Worm, Game::WormTeam), Index = Field<int>(Worm, Game::WormIndex);
    if (Team < 1 || Team > MaxTeams || Index < 1) return false;
    char Name[TeamNameSize + 1] = {};
    memcpy(Name, At<BYTE>(SetupInfo) + InfoTeams + (Team - 1) * InfoTeamSize + InfoTeamName, TeamNameSize);
    for (const Teams::FTeam& Folder : Folders) {
        if (_stricmp(Folder.Name.c_str(), Name) != 0) continue;
        if (Index > static_cast<int>(Folder.Worms.size()) || !Folder.Worms[Index - 1].Stats.bSet) return false;
        const Teams::FStats& Stats = Folder.Worms[Index - 1].Stats;
        *Out = {Stats.Int, Stats.Str, Stats.Agi};
        return true;
    }
    return false;
}

void OpenStats(lua_State* L) {
    lua_pushcfunction(L, AiStats);
    lua_setfield(L, -2, "stats");
}
