//What wkAI.dll knows of WA 3.8.1's worms and weapons: field offsets, states, messages and a few of the game's own routines.
#pragma once
#include "internal.h"

namespace Game {
const DWORD EntityState = 0x44, EntityWorld = 0x2C, EntityX = 0x84, EntityY = 0x88, EntityVX = 0x90, EntityVY = 0x94;
const DWORD WormTeam = 0xFC, WormIndex = 0x100, WormTurn = 0x104, WormSelectedWeapon = 0x170, WormSelectedAmmo = 0x174, WormHealth = 0x178;
const DWORD WormTurnSide = 0x1A8; //-1 facing left, +1 facing right.
const DWORD WormKeyUp = 0x1D4, WormKeyDown = 0x1D8, WormKeyLeft = 0x1DC, WormKeyRight = 0x1E0;
const DWORD WormHadInput = 0x154; //Set by the worm's input messages: only then does the game collect the crates in its reach.
const DWORD WormFuel = 0x220, WormWeaponsEnabled = 0x28C;
const DWORD WormAim = 0x24C;       //The aim a shot is built from: 0 straight down, 0x8000 level, 0x10000 straight up, on the side the worm faces.
const DWORD WormAimDrawn = 0x270;  //The aim the worm is drawn with.
const DWORD WormPower = 0x248;     //16.16, 0 to 1: grows by 0x369 a frame while fire is held, and a shot leaves at 24 px a frame times this.
const DWORD WormFuse = 0x2BC;      //The fuse a thrown weapon is set to, in seconds less one (0 to 4).
const DWORD WormBounce = 0x2C0;    //The bounce choice of a thrown weapon.
const DWORD WormJumpKind = 0x29C; //Set by the jump key: 1 the 60 degree jump forward, -1 the 80 degree jump backward (the key twice), 0 straight up.
const DWORD WormJumpFlip = 0x2A0; //Set by the jump-up key pressed again before take-off: the straight jump becomes a backflip.
const DWORD WorldTeamArena = 0x4628;
const int WeaponCount = 71;

const int StateStanding = 0x65, StateWalking = 0x66, StateReady = 0x67, StateGettingUp = 0x76, StateJumpPrepare = 0x77, StateJetpack = 0x78, StateParachute = 0x7D, StateFalling = 0x7E;
const int StateTumbling = 0x7F, StateHit = 0x80, StateBlasted = 0x81, StateDying = 0x82, StateDead = 0x87;
const DWORD MessageWalkLeft = 0x1E, MessageWalkRight = 0x1F;
const DWORD MessageJump = 0x24, MessageJumpUp = 0x25, MessageFire = 0x26, MessageRelease = 0x27;
const int WeaponJetPack = 62, WeaponParachute = 39;

inline int State(BYTE* Worm) { return Field<int>(Worm, EntityState); }
inline int X(BYTE* Worm) { return Field<int>(Worm, EntityX) >> 16; }
inline int Y(BYTE* Worm) { return Field<int>(Worm, EntityY) >> 16; }
//Standing, walking or standing with a weapon out.
inline bool Grounded(BYTE* Worm) { return State(Worm) == StateStanding || State(Worm) == StateWalking || State(Worm) == StateReady; }
inline bool Flying(BYTE* Worm) { return State(Worm) == StateJetpack; }

//WA's own routines.
void SetState(BYTE* Worm, int State);
void Message(BYTE* Worm, DWORD Message);
//The team's count of a weapon: 0 none (or still delayed), negative unlimited.
int Ammo(BYTE* Worm, int Weapon);
void SelectWeapon(BYTE* Worm, int Weapon, int Ammo);
}

//The id of the WormForge worm at Index (its `id` field: team * 16 + index), -1 for anything else.
int ToWormId(lua_State* L, int Index);
//The worm with that id when it is in the match, otherwise null.
BYTE* WormById(int Id);
