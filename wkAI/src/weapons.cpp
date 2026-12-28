//Weapon use for packs, as functions of the Lua table `ai`: WormForge can select a weapon for a worm but has no call that fires one.
//Every use goes through CanUse, which also holds the rule for a worm in flight.
#include "move.h"
#include "game.h"

#include <cstring>

namespace {
const char* const Names[Game::WeaponCount] = {
    "none", "bazooka", "homing_missile", "mortar", "homing_pigeon", "sheep_launcher", "grenade", "cluster_bomb", "banana_bomb", "battle_axe", "earthquake",
    "shotgun", "handgun", "uzi", "minigun", "longbow", "fire_punch", "dragon_ball", "kamikaze", "suicide_bomber", "prod", "dynamite", "mine", "sheep",
    "super_sheep", "aqua_sheep", "mole_bomb", "air_strike", "napalm_strike", "mail_strike", "mine_strike", "mole_squadron", "blow_torch", "pneumatic_drill",
    "girder", "baseball_bat", "girder_pack", "ninja_rope", "bungee", "parachute", "teleport", "scales_of_justice", "super_banana", "holy_grenade",
    "flame_thrower", "salvation_army", "mb_bomb", "petrol_bomb", "skunk", "ming_vase", "sheep_strike", "carpet_bomb", "mad_cow", "old_woman", "donkey",
    "nuclear_test", "armageddon", "skip_go", "surrender", "select_worm", "freeze", "magic_bullet", "jet_pack", "low_gravity", "fast_walk", "laser_sight",
    "invisibility", "damage_x2", "crate_spy", "double_turn_time", "crate_shower"};

//Weapons a worm in flight may use: the ones that are let go of and fall.
const int InFlight[] = {21, 22, 23, 26, 45, 46, 48, 49, 52, 53};
//Weapons whose use leaves the turn clock running: the tools a worm moves with, and the utilities.
const int KeepsTurn[] = {37, 38, 39, 59, 62, 63, 64, 65, 66, 67, 68, 69, 70};
const int MoveTimePercent = 130; //A running move must fit in the retreat time with this much to spare: moves run over their estimate.

BYTE* Releasing = nullptr; //The worm whose fire key is held down by a use.
int ReleaseIn = 0;
int ReleasePower = -1; //16.16 power the shot is let go with, -1 for what the hold gave it.
bool bCharging = false; //The key is held until the game's own power bar gets to ReleasePower.
int Held = 0;
const int MaxChargeFrames = 100; //A charge is let go after this many frames whatever the bar says.

//The worm and weapon ai.target last placed a marker for; a homing weapon is not fired without one.
BYTE* MarkedWorm = nullptr;
int MarkedWeapon = 0;

//Whether the weapon's record makes it a homing one, and the percent of full power it always leaves with (0 for one that is charged).
bool IsHoming(int Weapon, int* FixedPercent) {
    const DWORD WorldWeapons = 0x510, WeaponRecord = 0x1D0, RecordPower = 0x40, RecordType = 0xA4;
    BYTE* World = GameWorld();
    BYTE* Table = World ? Field<BYTE*>(World, WorldWeapons) : nullptr;
    if (!Table || IsBadReadPtr(Table + Weapon * WeaponRecord, WeaponRecord)) return false;
    BYTE* Record = Table + Weapon * WeaponRecord;
    *FixedPercent = Field<int>(Record, RecordPower);
    return Field<int>(Record, RecordType) == 1;
}

int ToWeapon(lua_State* L, int Index) {
    if (lua_type(L, Index) == LUA_TNUMBER) {
        int Id = static_cast<int>(lua_tointeger(L, Index));
        return Id > 0 && Id < Game::WeaponCount ? Id : 0;
    }
    const char* Name = luaL_checkstring(L, Index);
    for (int I = 1; I < Game::WeaponCount; ++I)
        if (strcmp(Names[I], Name) == 0) return I;
    return 0;
}

bool UsableInFlight(int Weapon) {
    for (int Id : InFlight)
        if (Id == Weapon) return true;
    return false;
}

//Whether the worm's running move, if it has one, can still be finished in the retreat time this weapon's use starts.
bool LeavesTime(BYTE* Worm, int Weapon) {
    for (int Id : KeepsTurn)
        if (Id == Weapon) return true;
    int Left = MoveFramesLeft(Worm);
    double Retreat = InRetreat() ? TurnSecondsLeft() : RetreatSeconds(Game::Flying(Worm));
    return Left < 0 || Retreat < 0 || Left * MoveTimePercent / 100 <= Retreat * 50;
}

//Null when the worm may use the weapon now, otherwise why not.
//`bAnyTime` leaves out the check that a running move still fits in the retreat time.
const char* CanUse(BYTE* Worm, int Weapon, bool bAnyTime = false) {
    if (!Weapon) return "unknown";
    if (!Worm || !Field<int>(Worm, Game::WormTurn)) return "not_active";
    if (Releasing) return "busy";
    if (Game::Flying(Worm) && !UsableInFlight(Weapon)) return "flying";
    if (Game::Ammo(Worm, Weapon) == 0) return "no_ammo";
    if (!bAnyTime && !LeavesTime(Worm, Weapon)) return "no_time";
    return nullptr;
}

int PushAnswer(lua_State* L, const char* Why) {
    lua_pushboolean(L, Why == nullptr);
    if (!Why) return 1;
    lua_pushstring(L, Why);
    return 2;
}

//ai.can_use(worm, weapon): true, or false and the reason.
//"no_time" means the worm's running move would not be finished when the retreat time this use starts runs out.
int WeaponsCanUse(lua_State* L) {
    return PushAnswer(L, CanUse(WormById(ToWormId(L, 1)), ToWeapon(L, 2)));
}

//ai.use(worm, weapon, {hold=, force=, aim=, facing=, power=, fuse=, charge=}): selects the weapon and presses fire, letting go after `hold` frames (default 1).
//With `charge` and `power` the key is held until the power bar has filled to that power, as a player does it.
//`force` uses it even when the running move would not be finished in the retreat time.
//`aim` is 0 straight down, 0.5 level, 1 straight up, on the side `facing` (-1 left, 1 right); `power` 0 to 1 is what the shot leaves with; `fuse` is in seconds.
//True, or false and the reason.
int WeaponsUse(lua_State* L) {
    BYTE* Worm = WormById(ToWormId(L, 1));
    int Weapon = ToWeapon(L, 2), Hold = 1;
    bool bForce = false, bCharge = false;
    double Aim = -1, Power = -1;
    int Facing = 0, Fuse = 0;
    if (lua_istable(L, 3)) {
        if (lua_getfield(L, 3, "hold") == LUA_TNUMBER) Hold = static_cast<int>(lua_tointeger(L, -1));
        lua_getfield(L, 3, "force");
        bForce = lua_toboolean(L, -1) != 0;
        if (lua_getfield(L, 3, "aim") == LUA_TNUMBER) Aim = lua_tonumber(L, -1);
        if (lua_getfield(L, 3, "facing") == LUA_TNUMBER) Facing = lua_tonumber(L, -1) < 0 ? -1 : 1;
        if (lua_getfield(L, 3, "power") == LUA_TNUMBER) Power = lua_tonumber(L, -1);
        if (lua_getfield(L, 3, "fuse") == LUA_TNUMBER) Fuse = static_cast<int>(lua_tointeger(L, -1));
        lua_getfield(L, 3, "charge");
        bCharge = lua_toboolean(L, -1) != 0;
        lua_pop(L, 7);
    }
    const char* Why = CanUse(Worm, Weapon, bForce);
    if (Why) return PushAnswer(L, Why);
    //A homing weapon wants its marker first, and the pigeon and the magic bullet leave at a power of their own.
    int FixedPercent = 0;
    if (IsHoming(Weapon, &FixedPercent)) {
        if (MarkedWorm != Worm || MarkedWeapon != Weapon) return PushAnswer(L, "no_target");
        if (FixedPercent > 0) {
            Power = -1;
            bCharge = false;
        }
        MarkedWorm = nullptr;
    }
    if (Facing) Field<int>(Worm, Game::WormTurnSide) = Facing;
    Game::SelectWeapon(Worm, Weapon, Game::Ammo(Worm, Weapon));
    if (Aim >= 0) {
        int Raw = static_cast<int>((Aim > 1 ? 1 : Aim) * 0x10000);
        Field<int>(Worm, Game::WormAim) = Raw;
        Field<int>(Worm, Game::WormAimDrawn) = Raw > 0xFFFF ? 0xFFFF : Raw;
    }
    if (Fuse > 0) Field<int>(Worm, Game::WormFuse) = (Fuse > 5 ? 5 : Fuse) - 1;
    Field<int>(Worm, Game::WormWeaponsEnabled) = 1;
    Game::Message(Worm, Game::MessageFire);
    Releasing = Worm;
    ReleaseIn = Hold < 1 ? 1 : Hold;
    ReleasePower = Power < 0 ? -1 : static_cast<int>((Power > 1 ? 1 : Power) * 0x10000);
    bCharging = bCharge && ReleasePower >= 0;
    Held = 0;
    Logf("weapon %s used at %d,%d (state 0x%X)", Names[Weapon], Game::X(Worm), Game::Y(Worm), Game::State(Worm));
    return PushAnswer(L, nullptr);
}

//The land cursor click, as WA's team entity takes it (handler 0x557310, message 0x32): team, worm, then x and y as two words.
const DWORD TeamHandleMessage = 0x557310, MessageCursorClick = 0x32;
const DWORD EntityParent = 0x4, TeamIndex = 0x38, TeamActive = 0x3C, TeamBusy = 0x44, TeamWorm = 0x48, TeamWeapon = 0x60;
const int WeaponTeleport = 40;

//ai.teleport(worm, pos): selects the teleport and clicks the land cursor at pos; the game moves the spot a little when the worm does not fit there.
//True when the worm is on its way (it stands at the place about 120 frames later and the turn ends), or false and the reason ("blocked" = the game refused).
int WeaponsTeleport(lua_State* L) {
    BYTE* Worm = WormById(ToWormId(L, 1));
    int X = 0, Y = 0;
    if (!ToPosition(L, 2, &X, &Y)) return PushAnswer(L, "no_position");
    const char* Why = CanUse(Worm, WeaponTeleport, true);
    if (Why) return PushAnswer(L, Why);
    if (!Game::Grounded(Worm)) return PushAnswer(L, "not_standing");
    BYTE* Team = Field<BYTE*>(Worm, EntityParent);
    if (!Team || IsBadReadPtr(Team, 0x430) || Field<int>(Team, TeamIndex) != Field<int>(Worm, Game::WormTeam) || Field<BYTE*>(Team, Game::EntityWorld) != Field<BYTE*>(Worm, Game::EntityWorld)
        || Field<int>(Team, TeamWorm) != Field<int>(Worm, Game::WormIndex) || !Field<int>(Team, TeamActive) || Field<int>(Team, TeamBusy)) {
        Logf("teleport: no team entity for the worm (parent %p)", Team);
        return PushAnswer(L, "no_team");
    }
    Game::SelectWeapon(Worm, WeaponTeleport, Game::Ammo(Worm, WeaponTeleport));
    Field<int>(Worm, Game::WormWeaponsEnabled) = 1;
    //The team keeps its own copy of the selected weapon, which the click goes by; selecting on the worm does not set it.
    Field<int>(Team, TeamWeapon) = WeaponTeleport;
    int Data[5] = {Field<int>(Team, TeamIndex), Field<int>(Team, TeamWorm), (X & 0xFFFF) | (Y << 16), 1, 1}; //The last two are a strike's side and a count the worm wants within 1 to 18.
    typedef void (__thiscall* FHandle)(BYTE*, BYTE*, DWORD, DWORD, BYTE*);
    reinterpret_cast<FHandle>(At<BYTE>(TeamHandleMessage))(Team, Team, MessageCursorClick, sizeof(Data), reinterpret_cast<BYTE*>(Data));
    //The click only places the target; the fire message sends the worm, which goes on its way some 20 frames later.
    const int Before = Game::State(Worm), FromX = Game::X(Worm), FromY = Game::Y(Worm);
    Game::Message(Worm, Game::MessageFire);
    Game::Message(Worm, Game::MessageRelease);
    const bool bGone = Game::State(Worm) != Before;
    Logf("teleport from %d,%d to %d,%d: %s (state 0x%X)", FromX, FromY, X, Y, bGone ? "sent" : "refused", Game::State(Worm));
    return PushAnswer(L, bGone ? nullptr : "blocked");
}

//ai.target(worm, weapon, pos): selects a weapon that takes a place (the homing ones) and clicks the land cursor at pos; ai.use then fires at it.
int WeaponsTarget(lua_State* L) {
    BYTE* Worm = WormById(ToWormId(L, 1));
    int Weapon = ToWeapon(L, 2), X = 0, Y = 0;
    if (!ToPosition(L, 3, &X, &Y)) return PushAnswer(L, "no_position");
    const char* Why = CanUse(Worm, Weapon, true);
    if (Why) return PushAnswer(L, Why);
    BYTE* Team = Field<BYTE*>(Worm, EntityParent);
    if (!Team || IsBadReadPtr(Team, 0x430) || Field<int>(Team, TeamIndex) != Field<int>(Worm, Game::WormTeam) || Field<int>(Team, TeamWorm) != Field<int>(Worm, Game::WormIndex) || !Field<int>(Team, TeamActive)
        || Field<int>(Team, TeamBusy))
        return PushAnswer(L, "no_team");
    Game::SelectWeapon(Worm, Weapon, Game::Ammo(Worm, Weapon));
    Field<int>(Worm, Game::WormWeaponsEnabled) = 1;
    Field<int>(Team, TeamWeapon) = Weapon;
    int Data[5] = {Field<int>(Team, TeamIndex), Field<int>(Team, TeamWorm), (X & 0xFFFF) | (Y << 16), 1, 1};
    typedef void (__thiscall* FHandle)(BYTE*, BYTE*, DWORD, DWORD, BYTE*);
    reinterpret_cast<FHandle>(At<BYTE>(TeamHandleMessage))(Team, Team, MessageCursorClick, sizeof(Data), reinterpret_cast<BYTE*>(Data));
    MarkedWorm = Worm;
    MarkedWeapon = Weapon;
    Logf("target for %s set at %d,%d: the worm has %d,%d", Names[Weapon], X, Y, Field<int>(Worm, 0x2E0) >> 16, Field<int>(Worm, 0x2E4) >> 16);
    return PushAnswer(L, nullptr);
}

//ai.is_using(): true while a use holds the fire key down.
int WeaponsIsUsing(lua_State* L) {
    lua_pushboolean(L, Releasing != nullptr);
    return 1;
}

//The state of a worm digging with the blow torch.
const int StateTorching = 0x71;

//ai.is_digging(worm): true while the worm digs with the blow torch.
int WeaponsIsDigging(lua_State* L) {
    BYTE* Worm = WormById(ToWormId(L, 1));
    lua_pushboolean(L, Worm && Game::State(Worm) == StateTorching);
    return 1;
}

//ai.stop_digging(worm): presses fire again, which puts the blow torch out; false when the worm is not digging.
int WeaponsStopDigging(lua_State* L) {
    BYTE* Worm = WormById(ToWormId(L, 1));
    bool bDigging = Worm && Field<int>(Worm, Game::WormTurn) && Game::State(Worm) == StateTorching;
    if (bDigging) Game::Message(Worm, Game::MessageFire);
    lua_pushboolean(L, bDigging);
    return 1;
}

//ai.collect(worm): marks the worm with the turn as having had input, as any key press does, so the game collects the crates in its reach; false when it has no turn.
//A worm that came down on a crate rests on it otherwise, with no ground under it in the nav data.
int WeaponsCollect(lua_State* L) {
    BYTE* Worm = WormById(ToWormId(L, 1));
    bool bActive = Worm && Field<int>(Worm, Game::WormTurn);
    if (bActive) Field<int>(Worm, Game::WormHadInput) = 1;
    lua_pushboolean(L, bActive);
    return 1;
}

//ai.usable_in_flight(weapon): whether a worm in flight may use it.
int WeaponsUsableInFlight(lua_State* L) {
    lua_pushboolean(L, UsableInFlight(ToWeapon(L, 1)));
    return 1;
}
}

void WeaponsFrame(BYTE* Worm) {
    if (!Releasing) return;
    if (Releasing == Worm) {
        ++Held;
        bool bDue = bCharging ? Field<int>(Worm, Game::WormPower) >= ReleasePower || Held >= MaxChargeFrames : --ReleaseIn <= 0;
        if (!bDue) return;
        if (bCharging) Logf("charged for %d frames: the bar was at %.3f, let go at %.3f", Held, Field<int>(Worm, Game::WormPower) / 65536.0, ReleasePower / 65536.0);
        if (ReleasePower >= 0) Field<int>(Worm, Game::WormPower) = ReleasePower;
        Game::Message(Worm, Game::MessageRelease);
    }
    Releasing = nullptr;
}

void WeaponsReset() {
    MarkedWorm = nullptr;
    Releasing = nullptr;
    ReleaseIn = 0;
    ReleasePower = -1;
    bCharging = false;
}

void OpenWeapons(lua_State* L) {
    const luaL_Reg Functions[] = {{"can_use", WeaponsCanUse}, {"teleport", WeaponsTeleport}, {"target", WeaponsTarget}, {"use", WeaponsUse}, {"is_using", WeaponsIsUsing}, {"is_digging", WeaponsIsDigging}, {"stop_digging", WeaponsStopDigging}, {"collect", WeaponsCollect}, {"usable_in_flight", WeaponsUsableInFlight}, {nullptr, nullptr}};
    luaL_setfuncs(L, Functions, 0);
}
