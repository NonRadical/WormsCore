//Shot solver: see shot.h. The flight rules are the ones measured in WA 3.8.1 (wkAI's shottest.lua logs every missile frame).
#include "shot.h"
#include <cmath>
#include <cstdlib>

namespace Shot {

bool FLand::Touching(int X, int Y) const {
    bool bInside = X >= 0 && Y >= 0 && X < W && Y < H;
    uint8_t* Known = Memo && bInside ? Memo + static_cast<size_t>(Y) * W + X : nullptr;
    if (Known && *Known) return *Known == 2;
    bool bTouching = false;
    for (int Dy = -2; Dy <= 2 && !bTouching; ++Dy)
        for (int Dx = -3; Dx <= 3 && !bTouching; ++Dx) bTouching = Solid(X + Dx, Y + Dy);
    if (Known) *Known = bTouching ? 2 : 1;
    return bTouching;
}

namespace {

const double Pi = 3.14159265358979323846;
const double FullSpeed = 24;      //Pixels a frame a shot leaves with at full power.
const int FuseFrames = 50, MaxFuse = 5;
const int MaxFrames = 600;        //A shot still in the air after this long is given up.
const int ShellPad = 2;            //Pixels a shell's mask is grown by on every side when it is flown.
const int GrazeWithin = 7;        //Pixels from land at which a shot in flight is passing too close: two real shells clipped land the model cleared by less.
const int GrazeFrom = 24;         //Pixels from the shooter before that is looked at, since the ground it stands on is always near.
const int GrazeBefore = 20;       //Pixels before where it goes off that it stops being looked at.
const double GrazeCost = 30;      //Pixels of miss a grazing shot counts as when tries are compared.
const double BounceCost = 2;      //Pixels of miss each bounce counts as: the flight is the game's own, but a throw with fewer bounces depends less on single pixels of land.
const double FrameCost = 0.02;    //Pixels of miss each frame of flight counts as, to prefer the flatter of two equal shots.

struct FDir { double X, Y; };

FDir Direction(double Aim, int Facing) {
    return {Facing * std::sin(Aim * Pi), std::cos(Aim * Pi)};
}

//The game's table sine (0x575640) and cosine (0x575670, Offset 0x100) of an angle on a 16-bit circle, between entries in a straight line.
long long TableSine(const int* T, int Angle, int Offset) {
    int I = ((Angle >> 6) & 0x3FF) + Offset;
    return T[I] + ((static_cast<long long>(T[I + 1] - T[I]) * ((Angle & 0x3F) << 10)) >> 16);
}

//A shot's direction and launch speed in 16.16, as the game works them out (0x51CB60, 0x51C3D0) from the aim and power the worm's fields hold.
//A worm facing left has its angle mirrored before the table is read, so left and right shots differ by a few units.
struct FLaunch {
    long long DX, DY, VX, VY;
};
FLaunch Launch(const FWorld& World, double Aim, double Power, int Facing) {
    const int AimField = static_cast<int>(Aim * 0x10000), PowerField = static_cast<int>((Power > 1 ? 1 : Power) * 0x10000);
    FLaunch L;
    if (World.Sine) {
        const int Angle = (Facing < 0 ? 0x20000 - AimField : AimField) / 2;
        L.DX = TableSine(World.Sine, Angle, 0);
        L.DY = TableSine(World.Sine, Angle, 0x100);
    } else {
        FDir Dir = Direction(Aim, Facing);
        L.DX = static_cast<long long>(Dir.X * 65536);
        L.DY = static_cast<long long>(Dir.Y * 65536);
    }
    L.VX = ((L.DX * PowerField) >> 16) * 24;
    L.VY = ((L.DY * PowerField) >> 16) * 24;
    return L;
}

bool Solid(const FLand& Grid, double X, double Y) {
    return Grid.Solid(static_cast<int>(std::floor(X)), static_cast<int>(std::floor(Y)));
}

//A shell's mask is the grenade's box, 7 wide and 5 high: a cross of points let it past corners of land the real one clipped.
//It is flown ShellPad px fatter all round: the flight is not the game's to the part of a pixel, and real shells went off on land the bare mask passed by a pixel or two.
bool Touches(const FLand& Grid, double X, double Y) {
    const int Px = static_cast<int>(std::floor(X)), Py = static_cast<int>(std::floor(Y));
    return Grid.Touching(Px - ShellPad, Py - ShellPad) || Grid.Touching(Px + ShellPad, Py - ShellPad) || Grid.Touching(Px - ShellPad, Py + ShellPad) || Grid.Touching(Px + ShellPad, Py + ShellPad);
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
    const FLaunch L = Launch(World, Aim, Power, Facing);
    double X = From.X + World.FracX + L.DX * Weapon.Start / 65536.0, Y = From.Y + World.FracY + L.DY * Weapon.Start / 65536.0;
    double VX = L.VX / 65536.0, VY = L.VY / 65536.0;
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

//16.16 fixed point, as the game moves things.
typedef long long FFixed;
const FFixed One = 0x10000;
const FFixed WallKeepsFixed = 0x9999, FloorKeepsFixed = 0x4CCC, SlideKeepsFixed = 0xF5C2; //0.6, 0.3 and 0.96: a grenade's fields +0x6C, +0x70 and +0x74.
const FFixed BounceSpeedFixed = 3 * One; //|vx| + |vy| over which a hit counts as a bounce.
const FFixed RestSpeedFixed = 0x6667; //A bounce that leaves |vx| + |vy| under this stops the weapon (0.4 px a frame, set up at 0x4FB680).

FFixed Mul(FFixed A, FFixed B) { return (A * B) >> 16; }
int Pixel(FFixed V) { return static_cast<int>(V >> 16); }

struct FBody {
    FFixed X, Y, VX, VY;
};

//What a thrown weapon bounces off: the land and the worm that threw it, which is not in the land.
struct FSolid {
    const FLand& Grid;
    Nav::FPoint Shooter;
    const Nav::FBody& Worm;
    bool OnShooter(int X, int Y) const {
        for (const Nav::FBodyRow& Row : Worm.Rows) {
            if (std::abs(Shooter.Y + Row.Dy - Y) <= 2 && Shooter.X + Row.Left <= X + 3 && Shooter.X + Row.Right >= X - 3) return true;
        }
        return false;
    }
    //The game's test (0x4FB9D0) at a pixel: land always stops it, another body only when the two did not overlap where this stretch began.
    bool Blocks(bool bOnShooterAtStart, int X, int Y) const { return Grid.Touching(X, Y) || (!bOnShooterAtStart && OnShooter(X, Y)); }
};

//The game's sweep (0x4FBDC0), checked frame for frame against 4192 recorded frames of real throws: moves the body along its speed for the rest of the frame.
//The longer axis goes a whole pixel at a time (the last step straight to the target) and the other follows in proportion.
//Returns 0 when nothing was hit, 1 for a floor or ceiling, 2 for a wall; Remaining is the share of the frame still to fly.
int Sweep(const FSolid& Solid, FBody& B, FFixed& Remaining) {
    const FFixed DX = Mul(B.VX, Remaining), DY = Mul(B.VY, Remaining);
    const FFixed TX = B.X + DX, TY = B.Y + DY;
    if (Pixel(TX) == Pixel(B.X) && Pixel(TY) == Pixel(B.Y)) {
        B.X = TX;
        B.Y = TY;
        Remaining = 0;
        return 0;
    }
    const bool bOnShooter = Solid.OnShooter(Pixel(B.X), Pixel(B.Y));
    const bool bXMajor = !(std::llabs(DX) < std::llabs(DY));
    const FFixed M0 = bXMajor ? B.X : B.Y, N0 = bXMajor ? B.Y : B.X;
    const FFixed DM = bXMajor ? DX : DY, DN = bXMajor ? DY : DX, TM = bXMajor ? TX : TY, TN = bXMajor ? TY : TX;
    auto Test = [&](FFixed Major, FFixed Minor) {
        return bXMajor ? Solid.Blocks(bOnShooter, Pixel(Major), Pixel(Minor)) : Solid.Blocks(bOnShooter, Pixel(Minor), Pixel(Major));
    };
    auto Put = [&](FFixed Major, FFixed Minor) {
        B.X = bXMajor ? Major : Minor;
        B.Y = bXMajor ? Minor : Major;
    };
    const FFixed Whole = ~static_cast<FFixed>(0xFFFF);
    const FFixed Step = M0 >= TM ? -One : One;
    FFixed LastM = M0, LastN = N0, Done = 0;
    for (;;) {
        const FFixed Next = std::llabs(TM - LastM) >= One ? ((LastM + Step) & Whole) : TM;
        //The longer axis is tested every step with the other axis where it was; a hit costs the time up to the step before.
        if (Test(Next, LastN)) {
            Put(Step < 0 ? (LastM & Whole) : (LastM | 0xFFFF), LastN);
            Remaining -= Mul(Remaining, Done);
            return bXMajor ? 2 : 1;
        }
        LastM = Next;
        Done = ((std::llabs(DM) - std::llabs(TM - Next)) << 16) / std::llabs(DM);
        const FFixed Side = N0 + Mul(DN, Done);
        if (Pixel(Side) != Pixel(LastN) && Test(Next, Side)) {
            Put(Next, TN < N0 ? (LastN & Whole) : (LastN | 0xFFFF));
            Remaining -= Mul(Remaining, Done);
            return bXMajor ? 1 : 2;
        }
        LastN = Side;
        if (Next == TM) break;
    }
    B.X = TX;
    B.Y = TY;
    Remaining = 0;
    return 0;
}

//Flies a bouncing shot as the game does (frame 0x4FCDF0, bounce 0x4FF490) and notes where it is when each fuse length runs out; a place off the map is marked by Frames = 0.
void FlyBouncing(const FLand& Grid, const FWorld& World, Nav::FPoint From, double Aim, double Power, int Facing, FResult At[MaxFuse], std::vector<double>* Path = nullptr) {
    const FLaunch L = Launch(World, Aim, Power, Facing);
    static const Nav::FBody Worm = Nav::DefaultBody();
    const FSolid Solid = {Grid, From, Worm};
    FBody B = {(static_cast<FFixed>(From.X) << 16) + static_cast<FFixed>(World.FracX * 65536), (static_cast<FFixed>(From.Y) << 16) + static_cast<FFixed>(World.FracY * 65536), L.VX, L.VY};
    const FFixed Gravity = std::llround(World.Gravity * 65536);
    int Bounces = 0;
    bool bLost = false;
    for (int Frame = 1; Frame <= MaxFuse * FuseFrames; ++Frame) {
        if (!bLost) {
            //Lying still on land it is left alone.
            if (B.VX || B.VY || !Solid.Blocks(Solid.OnShooter(Pixel(B.X), Pixel(B.Y)), Pixel(B.X), Pixel(B.Y) + 1)) B.VY += Gravity;
            //At most two stretches a frame: after a first bounce the rest of the frame is flown at the new speed, after a second it is lost.
            FFixed Remaining = One;
            for (int Hits = 0; Hits < 2 && Remaining; ++Hits) {
                int Side = Sweep(Solid, B, Remaining);
                if (!Side) break;
                //Rolling along the ground is a hit every frame: only the hard ones count as bounces.
                if (std::llabs(B.VX) + std::llabs(B.VY) > BounceSpeedFixed) ++Bounces;
                if (Side == 1) {
                    B.VX = Mul(B.VX, SlideKeepsFixed);
                    B.VY = -Mul(B.VY, FloorKeepsFixed);
                } else {
                    B.VX = -Mul(B.VX, WallKeepsFixed);
                    B.VY = Mul(B.VY, SlideKeepsFixed);
                }
                if (std::llabs(B.VX) + std::llabs(B.VY) < RestSpeedFixed) B.VX = B.VY = 0;
            }
            bLost = Lost(Grid, World, B.X / 65536.0, B.Y / 65536.0);
        }
        if (Path) Path->insert(Path->end(), {B.X / 65536.0, B.Y / 65536.0});
        if (Frame % FuseFrames) continue;
        FResult& R = At[Frame / FuseFrames - 1];
        R.X = B.X / 65536.0;
        R.Y = B.Y / 65536.0;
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
