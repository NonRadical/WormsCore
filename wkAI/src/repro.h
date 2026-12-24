//Repro records: what a failure looked like, kept on disk so it can be studied after the match.
#pragma once
#include "internal.h"
#include <string>

#include "../../wkNav/src/wkNav.h"

namespace Nav {
struct FMap;
}

//Calls Use with the navigation map as it is now and what is stamped into its land; false when there is none.
bool UseMap(void (*Use)(const Nav::FMap& Map, const FWkNavObstacle* Obstacles, int Count, void* User), void* User);

//True when records are kept: in a wkTest launch, or with the setting "ai": { "repro": 1 }.
bool ReproOn();
//Appends one record to wkAI\repro\repro.jsonl beside WA.exe, and saves the land it happened on unless that land is already there.
//Data is a JSON value.
//With bMarked the record gets the land as it was at the last ai.repro_mark(), for a failure only known after the land changed (a shot).
void Repro(const char* Kind, const std::string& Data, bool bMarked = false);
//Adds `repro` to the table on top of the stack (the `ai` table).
void OpenRepro(lua_State* L);
