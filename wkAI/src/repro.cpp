//Repro records: the land of the navigation data and the facts of a failure, written beside the game.
//A record is one line of repro.jsonl; its land is a file of its own, shared by every record made on the same land.
//The land file has navtest's layout (width, height, stride, bits per pixel, water level, then the rows), one bit a pixel, with the other worms and oil drums stamped in as the navigation saw them.
#include "repro.h"
#include "../../common/settings.h"
#include "../../wkNav/src/nav.h"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <vector>

namespace {
const int MaxRecords = 400; //Records kept in one run of the game.
const int MaxDepth = 12;    //Levels of a Lua table that are written.

int bOn = -1;
int Records = 0;
char Folder[MAX_PATH] = "";
char Session[32] = "";

bool Prepare() {
    if (*Folder) return true;
    GetModuleFileNameA(nullptr, Folder, MAX_PATH);
    char* Slash = strrchr(Folder, '\\');
    if (!Slash) return false;
    strcpy_s(Slash, Folder + MAX_PATH - Slash, "\\wkAI");
    CreateDirectoryA(Folder, nullptr);
    strcat_s(Folder, "\\repro");
    CreateDirectoryA(Folder, nullptr);
    time_t Now = time(nullptr);
    tm Local = {};
    localtime_s(&Local, &Now);
    strftime(Session, sizeof(Session), "%Y%m%d-%H%M%S", &Local);
    return true;
}

struct FLand {
    std::string Name, Facts;
};

//Saves the map's land bits under a name made from their hash and notes the map's facts.
void SaveLand(const Nav::FMap& Map, const FWkNavObstacle* Obstacles, int Count, void* User) {
    FLand& Land = *static_cast<FLand*>(User);
    int Stride = (Map.W + 7) / 8;
    std::vector<uint8_t> Bits(static_cast<size_t>(Stride) * Map.H);
    unsigned Hash = 2166136261u;
    for (int Y = 0; Y < Map.H; ++Y) {
        for (int X = 0; X < Map.W; ++X) {
            if (Map.Cells[static_cast<size_t>(Y) * Map.W + X] & Nav::ECell::Solid) Bits[static_cast<size_t>(Y) * Stride + (X >> 3)] |= static_cast<uint8_t>(1 << (X & 7));
        }
    }
    for (uint8_t Byte : Bits) Hash = (Hash ^ Byte) * 16777619u;
    char Name[40], Path[MAX_PATH];
    sprintf_s(Name, "land-%08x.grid", Hash);
    sprintf_s(Path, "%s\\%s", Folder, Name);
    if (GetFileAttributesA(Path) == INVALID_FILE_ATTRIBUTES) {
        FILE* File = nullptr;
        if (fopen_s(&File, Path, "wb") == 0 && File) {
            int Header[5] = {Map.W, Map.H, Stride, 1, Map.Rules.WaterY};
            fwrite(Header, 4, 5, File);
            fwrite(Bits.data(), 1, Bits.size(), File);
            fclose(File);
        }
    }
    Land.Name = Name;
    char Text[160];
    sprintf_s(Text, "\"w\":%d,\"h\":%d,\"water\":%d,\"turn_seconds\":%d,\"hazards\":[", Map.W, Map.H, Map.Rules.WaterY, Map.Rules.TurnSeconds);
    Land.Facts = Text;
    bool bFirst = true;
    for (const Nav::FHazard& H : Map.Rules.Hazards) {
        sprintf_s(Text, "%s[%d,%d,%d,%d,%d]", bFirst ? "" : ",", H.X, H.Y, H.Rx, H.Ry, H.bDiamond ? 1 : 0);
        Land.Facts += Text;
        bFirst = false;
    }
    //Obstacles: kind (18 a worm, 30 an oil drum), position, worm id, box.
    Land.Facts += "],\"obstacles\":[";
    for (int I = 0; I < Count; ++I) {
        const FWkNavObstacle& O = Obstacles[I];
        sprintf_s(Text, "%s[%d,%d,%d,%d,%d,%d,%d,%d]", I ? "," : "", O.Kind, O.X, O.Y, O.WormId, O.Left, O.Top, O.Right, O.Bottom);
        Land.Facts += Text;
    }
    Land.Facts += "]";
}

FLand Marked; //The land at the last ai.repro_mark().

void WriteString(std::string& Out, const char* Text) {
    Out += '"';
    for (const char* P = Text; *P; ++P) {
        if (*P == '"' || *P == '\\') Out += '\\';
        Out += static_cast<unsigned char>(*P) < 0x20 ? ' ' : *P;
    }
    Out += '"';
}

//Writes the Lua value at Index as JSON: a table with a first element is a list, a worm or other userdata with x and y is its position.
void WriteValue(lua_State* L, int Index, std::string& Out, int Depth) {
    Index = lua_absindex(L, Index);
    char Text[64];
    switch (lua_type(L, Index)) {
    case LUA_TBOOLEAN: Out += lua_toboolean(L, Index) ? "true" : "false"; return;
    case LUA_TNUMBER: {
        double Value = lua_tonumber(L, Index);
        if (Value == static_cast<long long>(Value)) sprintf_s(Text, "%lld", static_cast<long long>(Value));
        else sprintf_s(Text, "%.4f", Value);
        Out += Text;
        return;
    }
    case LUA_TSTRING: WriteString(Out, lua_tostring(L, Index)); return;
    case LUA_TUSERDATA: {
        int X = 0, Y = 0;
        if (!ToPosition(L, Index, &X, &Y)) break;
        sprintf_s(Text, "{\"x\":%d,\"y\":%d", X, Y);
        Out += Text;
        if (lua_getfield(L, Index, "id") == LUA_TNUMBER) {
            sprintf_s(Text, ",\"id\":%d", static_cast<int>(lua_tointeger(L, -1)));
            Out += Text;
        }
        lua_pop(L, 1);
        Out += '}';
        return;
    }
    case LUA_TTABLE: {
        if (Depth >= MaxDepth) break;
        size_t Count = static_cast<size_t>(lua_rawlen(L, Index));
        if (Count > 0) {
            Out += '[';
            for (size_t I = 1; I <= Count; ++I) {
                if (I > 1) Out += ',';
                lua_rawgeti(L, Index, static_cast<lua_Integer>(I));
                WriteValue(L, -1, Out, Depth + 1);
                lua_pop(L, 1);
            }
            Out += ']';
            return;
        }
        Out += '{';
        bool bFirst = true;
        lua_pushnil(L);
        while (lua_next(L, Index) != 0) {
            //Only named fields that hold data: functions and the like are left out.
            int Type = lua_type(L, -1);
            if (lua_type(L, -2) == LUA_TSTRING && (Type == LUA_TBOOLEAN || Type == LUA_TNUMBER || Type == LUA_TSTRING || Type == LUA_TTABLE || Type == LUA_TUSERDATA)) {
                if (!bFirst) Out += ',';
                bFirst = false;
                WriteString(Out, lua_tostring(L, -2));
                Out += ':';
                WriteValue(L, -1, Out, Depth + 1);
            }
            lua_pop(L, 1);
        }
        Out += '}';
        return;
    }
    default: break;
    }
    Out += "null";
}

//ai.repro(kind, data): keeps a record of a failure with the land it happened on; returns false when records are off.
int AiRepro(lua_State* L) {
    const char* Kind = luaL_checkstring(L, 1);
    if (!ReproOn()) {
        lua_pushboolean(L, 0);
        return 1;
    }
    std::string Data;
    if (lua_gettop(L) >= 2) WriteValue(L, 2, Data, 0);
    else Data = "null";
    Repro(Kind, Data, lua_toboolean(L, 3) != 0);
    lua_pushboolean(L, 1);
    return 1;
}

//ai.repro_mark(): keeps the land as it is now for a later ai.repro(kind, data, true).
int AiReproMark(lua_State* L) {
    bool bKept = ReproOn() && Prepare() && UseMap(SaveLand, &Marked);
    if (!bKept) Marked = FLand();
    lua_pushboolean(L, bKept);
    return 1;
}
}

bool ReproOn() {
    if (bOn < 0) bOn = strstr(GetCommandLineA(), "wktest=") != nullptr || WkSetting("ai", "repro", 0) != 0;
    return bOn != 0;
}

void Repro(const char* Kind, const std::string& Data, bool bMarked) {
    if (!ReproOn() || Records >= MaxRecords || !Prepare()) return;
    FLand Land;
    if (bMarked && !Marked.Name.empty()) Land = Marked;
    else if (!UseMap(SaveLand, &Land)) Land.Facts = "\"hazards\":[],\"obstacles\":[]";
    char Path[MAX_PATH];
    sprintf_s(Path, "%s\\repro.jsonl", Folder);
    FILE* File = nullptr;
    if (fopen_s(&File, Path, "a") != 0 || !File) return;
    fprintf(File, "{\"session\":\"%s\",\"n\":%d,\"frame\":%u,\"kind\":\"%s\",\"grid\":\"%s\",%s,\"data\":%s}\n", Session, ++Records, FrameNumber(), Kind, Land.Name.c_str(), Land.Facts.c_str(),
            Data.c_str());
    fclose(File);
    Logf("repro %d kept: %s", Records, Kind);
}

void OpenRepro(lua_State* L) {
    lua_pushcfunction(L, AiRepro);
    lua_setfield(L, -2, "repro");
    lua_pushcfunction(L, AiReproMark);
    lua_setfield(L, -2, "repro_mark");
}
