//Voices from team folders: a team's speech bank, and a bank of its own for any worm of the roster.
#pragma once
#include "teams.h"

namespace Voice {
//Hooks WA's speech loading and playing: call once at module load.
void Install(const wchar_t* GameDir, Teams::FLog Log);
}
