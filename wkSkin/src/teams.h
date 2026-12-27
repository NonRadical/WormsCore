//Teams built from folders: User\Teams\<folder>\team.json and roster.json beside WA.exe, kept apart from WA's own team file.
#pragma once
#include <string>
#include <vector>

namespace Teams {
//A voice as the config gives it: a bank folder (empty for none) and, per line name, the sound files to pick from.
struct FVoiceLine { std::string Key; std::vector<std::wstring> Files; };
struct FVoice { std::wstring Bank; std::vector<FVoiceLine> Lines; };
//One worm of a roster: its name, the hat picture's path (empty for none), the head size (1 = the stock head) and its own voice.
//bTeamVoice: a line its voice does not set is said as the team says it; without it the worm is silent there.
//Stats: "stats": { "int": .., "str": .., "agi": .. } in the roster entry, each 0 to 100; one left out, or every one of a worm without the object, is 60; the roster's total is then scaled to its budget (NormalizeStats).
struct FStats { bool bSet; int Int, Str, Agi; };
struct FWorm { std::string Name; std::wstring Hat; float HeadSize; FVoice Voice; bool bTeamVoice; FStats Stats; };
//A team folder: names are in the game's one byte character set, Cpu is 0 for a player's team and 1 to 5 for a computer team.
//bGameVoice: a line the team's voice does not set is said in the voice WA has for the team; without it the line is silent.
struct FTeam { std::wstring Folder; std::string Name; int Cpu; std::vector<FWorm> Worms; FVoice Voice; bool bGameVoice; };

typedef void (*FLog)(const char* Format, ...);

//Reads every team folder; a folder without a usable team.json is skipped and logged.
std::vector<FTeam> Read(const wchar_t* GameDir, FLog Log);
//Gives WA a team list made of the folders in place of its own: call once at module load, before WA reads its team file.
void Install(const wchar_t* GameDir, FLog Log);
}
