//Shot solver: see shot.h. The flight rules are the ones measured in WA 3.8.1 (wkAI's shottest.lua logs every missile frame).
#include "shot.h"
#include <cmath>

namespace Shot {

bool FLand::Touching(int X, int Y) const {
    bool bInside = X >= 0 && Y >= 0 && X < W && Y < H;
    uint8_t* Known = Memo && bInside ? Memo + static_cast<size_t>(Y) * W + X : nullptr;
    if (Known && *Known) return *Known == 2;
    bool bTouching = false;
    for (int Dy = -3; Dy <= 3 && !bTouching; ++Dy)
        for (int Dx = -3; Dx <= 3 && !bTouching; ++Dx) bTouching = Dx * Dx + Dy * Dy <= 10 && Solid(X + Dx, Y + Dy);
    if (Known) *Known = bTouching ? 2 : 1;
    return bTouching;
}

namespace {

const double Pi = 3.14159265358979323846;
const double FullSpeed = 24;      //Pixels a frame a shot leaves with at full power.
const double WallKeeps = 0.6;     //Share of the sideways speed a bounce off a wall gives back.
const double FloorKeeps = 0.3;    //Share of the up or down speed a bounce off a floor or ceiling gives back.
const double SlideKeeps = 0.96;   //Share of the speed on the other axis kept in a bounce.
const double RestSpeed = 0.3;     //A bounce slower than this leaves the weapon lying still.
const int FuseFrames = 50, MaxFuse = 5;
const int MaxFrames = 600;        //A shot still in the air after this long is given up.
const int Clearance = 3;          //Pixels of land-free room a shot that goes off on contact is flown with.
const int GrazeWithin = 7;        //Pixels from land at which a shot in flight is passing too close: two real shells clipped land the model cleared by less.
const int GrazeFrom = 24;         //Pixels from the shooter before that is looked at, since the ground it stands on is always near.
const int GrazeBefore = 20;       //Pixels before where it goes off that it stops being looked at.
const double GrazeCost = 30;      //Pixels of miss a grazing shot counts as when tries are compared.
const double BounceCost = 10;     //Pixels of miss each bounce counts as: bounces are where the real flight leaves the model (four grenades went 50 to 290 px off from their first bounce on).
const double FrameCost = 0.02;    //Pixels of miss each frame of flight counts as, to prefer the flatter of two equal shots.

struct FDir { double X, Y; };

FDir Direction(double Aim, int Facing) {
    return {Facing * std::sin(Aim * Pi), std::cos(Aim * Pi)};
}

bool Solid(const FLand& Grid, double X, double Y) {
    return Grid.Solid(static_cast<int>(std::floor(X)), static_cast<int>(std::floor(Y)));
}

bool Blocked(const FLand& Grid, double X, double Y) {
    return Grid.Touching(static_cast<int>(std::floor(X)), static_cast<int>(std::floor(Y)));
}

bool Touches(const FLand& Grid, double X, double Y) {
    return Solid(Grid, X, Y) || Solid(Grid, X - Clearance, Y) || Solid(Grid, X + Clearance, Y) || Solid(Grid, X, Y - Clearance) || Solid(Grid, X, Y + Clearance);
}

bool Near(const FLand& Grid, double X, double Y, int R) {
    return Solid(Grid, X - R, Y) || Solid(Grid, X + R, Y) || Solid(Grid, X, Y - R) || Solid(Grid, X, Y + R) || Solid(Grid, X - R * 0.7, Y - R * 0.7) || Solid(Grid, X + R * 0.7, Y - R * 0.7)
           || Solid(Grid, X - R * 0.7, Y + R * 0.7) || Solid(Grid, X + R * 0.7, Y + R * 0.7);
}

bool Lost(const FLand& Grid, const FWorld& World, double X, double Y) {
    return X < 0 || X >= Grid.W || Y >= World.WaterY || Y >= Grid.H;
}

double Distance(double X, double Y, Nav::FPoint To) {
    return std::hypot(X - To.X, Y - To.Y);
}

//Flies a shot that goes off on contact; false when it leaves the map.
bool FlyContact(const FLand& Grid, const FWorld& World, const FWeapon& Weapon, Nav::FPoint From, double Aim, double Power, int Facing, FResult* Out, std::vector<double>* Path = nullptr) {
    FDir Dir = Direction(Aim, Facing);
    double X = From.X + Dir.X * Weapon.Start, Y = From.Y + Dir.Y * Weapon.Start;
    double VX = Dir.X * FullSpeed * Power, VY = Dir.Y * FullSpeed * Power;
    double NearX = 0, NearY = 0;
    bool bNear = false, bGrazed = false;
    for (int Frame = 1; Frame <= MaxFrames; ++Frame) {
        if (Weapon.bWind) VX += World.Wind;
        VY += World.Gravity;
        int Steps = static_cast<int>(std::ceil(std::fmax(std::fabs(VX), std::fabs(VY))));
        if (Steps < 1) Steps = 1;
        for (int Step = 0; Step < Steps; ++Step) {
            X += VX / Steps;
            Y += VY / Steps;
            if (Lost(Grid, World, X, Y)) return false;
            if (!Touches(Grid, X, Y)) {
                //The last place it passed close by land, once it is well away from the shooter.
                if (std::hypot(X - From.X, Y - From.Y) >= GrazeFrom && Near(Grid, X, Y, GrazeWithin)) NearX = X, NearY = Y, bNear = true;
                else if (bNear && std::hypot(X - NearX, Y - NearY) > GrazeBefore) bGrazed = true;
                continue;
            }
            Out->X = X;
            Out->Y = Y;
            Out->Frames = Frame;
            //Close to land and then clear of it again: land passed in flight, not the land it ends on.
            Out->bGrazes = bGrazed;
            return true;
        }
        if (Path) Path->insert(Path->end(), {X, Y});
    }
    return false;
}

//Flies a bouncing shot and notes where it is when each fuse length runs out; a place off the map is marked by Frames = 0.
void FlyBouncing(const FLand& Grid, const FWorld& World, Nav::FPoint From, double Aim, double Power, int Facing, FResult At[MaxFuse], std::vector<double>* Path = nullptr) {
    FDir Dir = Direction(Aim, Facing);
    double X = From.X, Y = From.Y;
    double VX = Dir.X * FullSpeed * Power, VY = Dir.Y * FullSpeed * Power;
    int Bounces = 0;
    bool bLost = false, bResting = false;
    for (int Frame = 1; Frame <= MaxFuse * FuseFrames; ++Frame) {
        if (!bLost && !bResting) {
            VY += World.Gravity;
            int Steps = static_cast<int>(std::ceil(std::fmax(std::fabs(VX), std::fabs(VY))));
            if (Steps < 1) Steps = 1;
            for (int Step = 0; Step < Steps; ++Step) {
                //The game moves it on one axis at a time, a blocked axis bounces, and the rest of the frame goes on at the new speed.
                bool bBounced = false;
                double NX = X + VX / Steps;
                if (Blocked(Grid, NX, Y)) {
                    VX = -VX * WallKeeps;
                    VY *= SlideKeeps;
                    bBounced = true;
                } else {
                    X = NX;
                }
                double NY = Y + VY / Steps;
                if (Blocked(Grid, X, NY)) {
                    VY = -VY * FloorKeeps;
                    VX *= SlideKeeps;
                    bBounced = true;
                } else {
                    Y = NY;
                }
                if (Lost(Grid, World, X, Y)) {
                    bLost = true;
                    break;
                }
                if (!bBounced) continue;
                ++Bounces;
                bResting = std::hypot(VX, VY) < RestSpeed;
                if (bResting) break;
            }
        }
        if (Path) Path->insert(Path->end(), {X, Y});
        if (Frame % FuseFrames) continue;
        FResult& R = At[Frame / FuseFrames - 1];
        R.X = X;
        R.Y = Y;
        R.Frames = bLost ? 0 : Frame;
        R.Fuse = Frame / FuseFrames;
        R.Bounces = Bounces;
    }
}

struct FBest {
    FResult Result;
    double Cost = 1e30;
    bool bFound = false;
    void Offer(const FResult& R, Nav::FPoint Target, double Aim, double Power, int Facing) {
        double Miss = Distance(R.X, R.Y, Target);
        double Offered = Miss + R.Bounces * BounceCost + R.Frames * FrameCost + (R.bGrazes ? GrazeCost : 0);
        if (bFound && Offered >= Cost) return;
        bFound = true;
        Cost = Offered;
        Result = R;
        Result.Miss = Miss;
        Result.Aim = Aim;
        Result.Power = Power;
        Result.Facing = Facing;
    }
};

//The power that takes a shot at this aim through the target when no land is in the way; 0 when there is none.
double PowerThrough(const FWorld& World, const FWeapon& Weapon, Nav::FPoint From, Nav::FPoint Target, double Aim, int Facing) {
    FDir Dir = Direction(Aim, Facing);
    double DX = Target.X - (From.X + Dir.X * Weapon.Start), DY = Target.Y - (From.Y + Dir.Y * Weapon.Start);
    double Wind = Weapon.bWind ? World.Wind : 0;
    double Under = Wind * Dir.Y - World.Gravity * Dir.X;
    if (std::fabs(Under) < 1e-9) return 0;
    //With speed added before position each frame, t frames add a * t * (t + 1) / 2.
    double K = 2 * (DX * Dir.Y - DY * Dir.X) / Under;
    if (K <= 0) return 0;
    double T = (std::sqrt(1 + 4 * K) - 1) / 2;
    double Along = std::fabs(Dir.X) > std::fabs(Dir.Y) ? (DX - Wind * K / 2) / (Dir.X * T) : (DY - World.Gravity * K / 2) / (Dir.Y * T);
    double Power = Along / FullSpeed;
    return Power > 0 && Power <= 1.05 ? std::fmin(Power, 1.0) : 0;
}

void TryContact(const FLand& Grid, const FWorld& World, const FWeapon& Weapon, Nav::FPoint From, Nav::FPoint Target, double Aim, int Facing, FBest& Best) {
    double Power = PowerThrough(World, Weapon, From, Target, Aim, Facing);
    if (Power < 0.03) return;
    FResult R;
    if (FlyContact(Grid, World, Weapon, From, Aim, Power, Facing, &R)) Best.Offer(R, Target, Aim, Power, Facing);
}

void TryBouncing(const FLand& Grid, const FWorld& World, Nav::FPoint From, Nav::FPoint Target, double Aim, double Power, int Facing, FBest& Best) {
    FResult At[MaxFuse];
    FlyBouncing(Grid, World, From, Aim, Power, Facing, At);
    for (const FResult& R : At)
        if (R.Frames > 0) Best.Offer(R, Target, Aim, Power, Facing);
}

}

void Path(const FLand& Grid, const FWorld& World, const FWeapon& Weapon, Nav::FPoint From, double Aim, double Power, int Facing, std::vector<double>* Out) {
    FResult At[MaxFuse];
    if (Weapon.bBounces) FlyBouncing(Grid, World, From, Aim, Power, Facing, At, Out);
    else FlyContact(Grid, World, Weapon, From, Aim, Power, Facing, At, Out);
}

bool Solve(const FLand& Grid, const FWorld& World, const FWeapon& Weapon, Nav::FPoint From, Nav::FPoint Target, FResult* Out) {
    const double AimFrom = 0.2, AimTo = 0.98, Coarse = 0.02, Fine = 0.005;
    int Facing = Target.X >= From.X ? 1 : -1;
    FBest Best;
    if (!Weapon.bBounces) {
        for (double Aim = AimFrom; Aim <= AimTo; Aim += Coarse) TryContact(Grid, World, Weapon, From, Target, Aim, Facing, Best);
        if (!Best.bFound) return false;
        double Around = Best.Result.Aim;
        for (double Aim = Around - Coarse + Fine; Aim < Around + Coarse; Aim += Fine) TryContact(Grid, World, Weapon, From, Target, Aim, Facing, Best);
    } else {
        const double PowerStep = 0.075;
        for (double Aim = 0.3; Aim <= AimTo; Aim += Coarse)
            for (double Power = 0.1; Power <= 1.0; Power += PowerStep) TryBouncing(Grid, World, From, Target, Aim, Power, Facing, Best);
        if (!Best.bFound) return false;
        double Aim = Best.Result.Aim, Around = Best.Result.Power;
        for (double Power = Around - PowerStep + 0.015; Power < Around + PowerStep; Power += 0.015)
            if (Power > 0.03 && Power <= 1.0) TryBouncing(Grid, World, From, Target, Aim, Power, Facing, Best);
    }
    *Out = Best.Result;
    return true;
}

}
