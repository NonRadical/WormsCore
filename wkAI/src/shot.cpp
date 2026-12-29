//Shot solver: see shot.h. The flight rules are the ones measured in WA 3.8.1 (wkAI's shottest.lua logs every missile frame).
#include "shot.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace Shot {

bool FLand::Touching(int X, int Y) const {
    for (int I = 0; I < LooseCount; ++I)
        if (X + 3 >= Loose[I].Left && X - 3 <= Loose[I].Right && Y + 2 >= Loose[I].Top && Y - 2 <= Loose[I].Bottom) return true;
    //The memo holds the map's own land only: the loose boxes change without it.
    if (X + 3 < 0 || Y + 2 < 0 || X - 3 >= W || Y - 2 >= H) return false;
    bool bInside = X >= 0 && Y >= 0 && X < W && Y < H;
    uint8_t* Known = Memo && bInside ? Memo + static_cast<size_t>(Y) * W + X : nullptr;
    if (Known && *Known) return *Known == 2;
    bool bTouching = false;
    for (int Py = std::max(Y - 2, 0); Py <= std::min(Y + 2, H - 1) && !bTouching; ++Py) {
        const uint8_t* Row = Cells + static_cast<size_t>(Py) * W;
        for (int Px = std::max(X - 3, 0); Px <= std::min(X + 3, W - 1) && !bTouching; ++Px) bTouching = (Row[Px] & Nav::ECell::Solid) != 0;
    }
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
const size_t MaxRated = 12;       //Tries flown again under the aim error, the cheapest first.
const double LostMiss = 150;      //Pixels of miss a flight that leaves the map counts as at least, when a try is rated under error.
const double FuseBeside = 0.15;   //Share of throws that go off a second early, and a second late, when the fuse may be off by one.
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
            if (Path) Path->insert(Path->end(), {X, Y});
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
    //The box round every pixel that can touch the shooter, so the rows are only walked near it.
    int Left = 0, Top = 0, Right = 0, Bottom = 0;
    FSolid(const FLand& InGrid, Nav::FPoint InShooter, const Nav::FBody& InWorm) : Grid(InGrid), Shooter(InShooter), Worm(InWorm) {
        Left = Right = Shooter.X;
        Top = Bottom = Shooter.Y;
        for (const Nav::FBodyRow& Row : Worm.Rows) {
            Left = std::min(Left, Shooter.X + Row.Left - 3);
            Right = std::max(Right, Shooter.X + Row.Right + 3);
            Top = std::min(Top, Shooter.Y + Row.Dy - 2);
            Bottom = std::max(Bottom, Shooter.Y + Row.Dy + 2);
        }
    }
    bool OnShooter(int X, int Y) const {
        if (X < Left || X > Right || Y < Top || Y > Bottom) return false;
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
    const FSolid Solid(Grid, From, Worm);
    FBody B = {(static_cast<FFixed>(From.X) << 16) + static_cast<FFixed>(World.FracX * 65536), (static_cast<FFixed>(From.Y) << 16) + static_cast<FFixed>(World.FracY * 65536), L.VX, L.VY};
    const FFixed Gravity = std::llround(World.Gravity * 65536);
    int Bounces = 0;
    bool bLost = false;
    for (int Frame = 1; Frame <= MaxFuse * FuseFrames; ++Frame) {
        if (!bLost) {
            //Lying still on land it is left alone.
            const bool bResting = !B.VX && !B.VY && Solid.Blocks(Solid.OnShooter(Pixel(B.X), Pixel(B.Y)), Pixel(B.X), Pixel(B.Y) + 1);
            if (!bResting) B.VY += Gravity;
            //Nothing moves it again, so every later fuse finds it here.
            if (bResting && !Path) {
                for (int Fuse = (Frame - 1) / FuseFrames + 1; Fuse <= MaxFuse; ++Fuse) {
                    FResult& R = At[Fuse - 1];
                    R.X = B.X / 65536.0;
                    R.Y = B.Y / 65536.0;
                    R.Frames = Fuse * FuseFrames;
                    R.Fuse = Fuse;
                    R.Bounces = Bounces;
                }
                return;
            }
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
            //Off the map it stays lost: the later fuses keep their Frames = 0.
            if (bLost && !Path) return;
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

FDrop FlyDropped(const FLand& Grid, const FWorld& World, const FDropped& Weapon, Nav::FPoint From, int Facing, std::vector<double>* Path) {
    const FLaunch L = Launch(World, Weapon.Aim, Weapon.Power, Facing);
    static const Nav::FBody Worm = Nav::DefaultBody();
    const FSolid Solid(Grid, From, Worm);
    FBody B = {(static_cast<FFixed>(From.X) << 16) + static_cast<FFixed>(World.FracX * 65536), (static_cast<FFixed>(From.Y) << 16) + static_cast<FFixed>(World.FracY * 65536), L.VX, L.VY};
    const FFixed Gravity = std::llround(World.Gravity * 65536);
    FDrop Out;
    for (int Frame = 1; Frame <= Weapon.Frames; ++Frame) {
        Out.bResting = !B.VX && !B.VY && Solid.Blocks(Solid.OnShooter(Pixel(B.X), Pixel(B.Y)), Pixel(B.X), Pixel(B.Y) + 1);
        if (Out.bResting) break;
        B.VY += Gravity;
        FFixed Remaining = One;
        for (int Hits = 0; Hits < 2 && Remaining; ++Hits) {
            const int Side = Sweep(Solid, B, Remaining);
            if (!Side) break;
            if (std::llabs(B.VX) + std::llabs(B.VY) > BounceSpeedFixed) ++Out.Bounces;
            if (Side == 1) {
                B.VX = Mul(B.VX, Weapon.SlideKeeps);
                B.VY = -Mul(B.VY, Weapon.FloorKeeps);
            } else {
                B.VX = -Mul(B.VX, Weapon.WallKeeps);
                B.VY = Mul(B.VY, Weapon.SlideKeeps);
            }
            if (std::llabs(B.VX) + std::llabs(B.VY) < RestSpeedFixed) B.VX = B.VY = 0;
        }
        Out.Frames = Frame;
        if (Path) Path->insert(Path->end(), {B.X / 65536.0, B.Y / 65536.0});
        Out.bLost = Lost(Grid, World, B.X / 65536.0, B.Y / 65536.0);
        if (Out.bLost) break;
    }
    Out.X = B.X / 65536.0;
    Out.Y = B.Y / 65536.0;
    return Out;
}

//One flight tried, with what it costs when tries are compared.
struct FTry {
    FResult Result;
    double Cost = 0;
    double Tie = 0; //Decides between equal costs: the cost by the miss, when a judge's value is the cost.
    bool Beats(const FTry& Other) const { return Cost < Other.Cost || (Cost == Other.Cost && Tie < Other.Tie); }
};

struct FTries {
    std::vector<FTry> List;
    void Offer(const FResult& R, Nav::FPoint Target, double Aim, double Power, int Facing) {
        FTry T;
        T.Result = R;
        T.Result.Miss = Distance(R.X, R.Y, Target);
        T.Result.Aim = Aim;
        T.Result.Power = Power;
        T.Result.Facing = Facing;
        T.Cost = T.Result.Miss + R.Bounces * BounceCost + R.Frames * FrameCost + (R.bGrazes ? GrazeCost : 0);
        List.push_back(T);
    }
    //The cheapest try from index First on, the earliest of equals; null when there is none.
    FTry* Best(size_t First = 0) {
        FTry* Found = nullptr;
        for (size_t I = First; I < List.size(); ++I)
            if (!Found || List[I].Cost < Found->Cost) Found = &List[I];
        return Found;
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

void TryContact(const FLand& Grid, const FWorld& World, const FWeapon& Weapon, Nav::FPoint From, Nav::FPoint Target, double Aim, int Facing, FTries& Tries) {
    double Power = PowerThrough(World, Weapon, From, Target, Aim, Facing);
    if (Power < 0.03) return;
    FResult R;
    if (FlyContact(Grid, World, Weapon, From, Aim, Power, Facing, &R)) Tries.Offer(R, Target, Aim, Power, Facing);
}

void TryBouncing(const FLand& Grid, const FWorld& World, Nav::FPoint From, Nav::FPoint Target, double Aim, double Power, int Facing, FTries& Tries) {
    FResult At[MaxFuse];
    FlyBouncing(Grid, World, From, Aim, Power, Facing, At);
    for (const FResult& R : At)
        if (R.Frames > 0) Tries.Offer(R, Target, Aim, Power, Facing);
}

//Everything a rating needs to fly a try again.
struct FRater {
    const FLand& Grid;
    const FWorld& World;
    const FWeapon& Weapon;
    Nav::FPoint From, Target;
    const FError& Error;
    const FJudge* Judge;

    //How far from the target one flight goes off, and how near the shooter; a flight that leaves the map counts as a miss by the whole distance.
    void Count(const FResult& R, bool bOnMap, double Weight, double& Sum, double& Worst, double& Closest) const {
        const double Miss = bOnMap ? Distance(R.X, R.Y, Target) : std::fmax(LostMiss, Distance(From.X, From.Y, Target));
        if (bOnMap) Closest = std::fmin(Closest, Distance(R.X, R.Y, From));
        Worst = std::fmax(Worst, Miss);
        Sum += Miss * Weight;
    }

    //Flies the try with its aim and power moved by these shares of the error, a fuse error spread over the fuses beside its own.
    void Fly(const FResult& T, double AimShare, double PowerShare, double Weight, double& Sum, double& Worst, double& Closest) const {
        const double Aim = std::fmin(1.0, std::fmax(0.0, T.Aim + AimShare * Error.Aim)), Power = std::fmin(1.0, std::fmax(0.01, T.Power + PowerShare * Error.Power));
        if (!Weapon.bBounces) {
            FResult R;
            Count(R, FlyContact(Grid, World, Weapon, From, Aim, Power, T.Facing, &R), Weight, Sum, Worst, Closest);
            return;
        }
        FResult At[MaxFuse];
        FlyBouncing(Grid, World, From, Aim, Power, T.Facing, At);
        const double Beside = Error.Fuse > 0 ? FuseBeside : 0;
        for (int Off = -1; Off <= 1; ++Off) {
            const double Share = Off ? Beside : 1 - 2 * Beside;
            const FResult& R = At[std::min(MaxFuse, std::max(1, T.Fuse + Off)) - 1];
            if (Share > 0) Count(R, R.Frames > 0, Weight * Share, Sum, Worst, Closest);
        }
    }

    //Fills in what to expect of a try when aim and power are off by up to the error, and makes that its cost.
    //A judge is then asked once, about the place the try itself goes off, and its value becomes the cost.
    void Rate(FTry& T) const {
        //Shares of the error flown: out along each axis and into each corner, the try itself counted twice.
        static const double Shares[][2] = {{0.7, 0}, {-0.7, 0}, {0, 0.7}, {0, -0.7}, {0.5, 0.5}, {0.5, -0.5}, {-0.5, 0.5}, {-0.5, -0.5}};
        double Sum = T.Result.Miss * 2, Weights = 2, Worst = T.Result.Miss, Closest = Distance(T.Result.X, T.Result.Y, From);
        //A fuse that may be off moves even the perfect throw.
        if (Weapon.bBounces && Error.Fuse > 0) {
            Sum = 0, Worst = 0;
            Fly(T.Result, 0, 0, 2, Sum, Worst, Closest);
        }
        for (const double* Share : Shares) {
            if ((Share[0] == 0 || Error.Aim <= 0) && (Share[1] == 0 || Error.Power <= 0)) continue;
            Fly(T.Result, Share[0], Share[1], 1, Sum, Worst, Closest);
            Weights += 1;
        }
        T.Result.bRated = true;
        T.Result.ExpectedMiss = Sum / Weights;
        T.Result.WorstMiss = Worst;
        T.Result.Closest = Closest;
        T.Cost += T.Result.ExpectedMiss - T.Result.Miss;
        if (Judge) {
            T.Result.bJudged = true;
            T.Result.Value = Judge->Rate(Judge->User, T.Result);
            T.Tie = T.Cost;
            T.Cost = -T.Result.Value;
        }
    }
};

//The cheapest tries, at most MaxRated of them and no two neighbours on the grid of aims and powers, rated under the error; the best of them, null when there is no try.
FTry* RateBest(FTries& Tries, const FRater& Rater, double AimApart, double PowerApart) {
    std::vector<FTry*> Order;
    for (FTry& T : Tries.List) Order.push_back(&T);
    std::stable_sort(Order.begin(), Order.end(), [](const FTry* A, const FTry* B) { return A->Cost < B->Cost; });
    std::vector<FTry*> Picked;
    for (FTry* T : Order) {
        bool bNear = false;
        for (const FTry* P : Picked) bNear = bNear || (std::fabs(P->Result.Aim - T->Result.Aim) < AimApart && std::fabs(P->Result.Power - T->Result.Power) < PowerApart);
        if (!bNear) Picked.push_back(T);
        if (Picked.size() >= MaxRated) break;
    }
    FTry* Best = nullptr;
    for (FTry* T : Picked) {
        Rater.Rate(*T);
        if (!Best || T->Beats(*Best)) Best = T;
    }
    return Best;
}

//Homing weapons (missile type 1): a ballistic start, then the game's steering toward the marker each frame, then ballistic again.
//Ported from the game's routines: the timer 0x50ABA0, the steering 0x509EB0 and the land avoidance 0x50A020.
const int HomingStart = 14;        //Pixels along the aim from the worm to where it starts.
const int HomingMaxFrames = 800;
const int HomingTick = 20;         //What the arm and homing times lose a frame.
const int HomingCap = 0x100000;    //The most either axis of its speed gets, 16 px a frame.
const int DodgeSpeed = 0xC0000;    //Its speed while it turns away from land, 12 px a frame.
const int LookStep = 10, LookCost = 20, LookMost = 300, TurnDivisor = 700;

struct FHomingState {
    int HX = 0, HY = 0; //The speed the steering keeps for itself, which gravity does not touch.
    bool bSteering = false;
    int Arm = 0, Time = 0;
};

int ClampSpeed(int V) { return V < -HomingCap ? -HomingCap : V > HomingCap ? HomingCap : V; }
int Div16(int A, int B) { return B == 0 ? 0 : static_cast<int>((static_cast<long long>(A) << 16) / B); }
int Mul16(int A, int B) { return static_cast<int>((static_cast<long long>(A) * B) >> 16); }

//The land alone, as the avoidance looks at it: worms and oil drums are stamped into the cells but are not land.
bool LandOnly(const FLand& Grid, int X, int Y) {
    if (X < 0 || Y < 0 || X >= Grid.W || Y >= Grid.H) return false;
    if ((Grid.Cells[static_cast<size_t>(Y) * Grid.W + X] & Nav::ECell::Solid) == 0) return false;
    for (int I = 0; I < Grid.LooseCount; ++I)
        if (X >= Grid.Loose[I].Left && X <= Grid.Loose[I].Right && Y >= Grid.Loose[I].Top && Y <= Grid.Loose[I].Bottom) return false;
    for (int I = 0; I < Grid.NotLandCount; ++I)
        if (X >= Grid.NotLand[I].Left && X <= Grid.NotLand[I].Right && Y >= Grid.NotLand[I].Top && Y <= Grid.NotLand[I].Bottom) return false;
    return true;
}

//0x509EB0: adds 2 px a frame toward the marker, times a gain of 0.25 to 1 that grows as it gets near, and caps the speed with its direction kept.
void Steer(const FHomingWorld& Game, FBody& B, FHomingState& S, int TX, int TY) {
    if (!S.bSteering) {
        S.HX = static_cast<int>(B.VX);
        S.HY = static_cast<int>(B.VY);
        S.bSteering = true;
    }
    int To[2] = {TX - static_cast<int>(B.X), TY - static_cast<int>(B.Y)};
    const int Dist = Game.Length(To);
    if (Dist < 0x10000) return;
    const int Whole = Game.Width << 16, Quarter = Whole / 4, Left = Whole - Dist;
    const int Gain = (Left < Quarter ? Quarter : Left > Whole ? Whole : Left) / Game.Width;
    const int BX = S.HX + 2 * Mul16(To[0], Gain), CY = S.HY + 2 * Mul16(To[1], Gain);
    int VX = ClampSpeed(BX), VY;
    if (VX == BX) {
        VY = ClampSpeed(CY);
        if (VY != CY) VX = Div16(Mul16(VY, BX), CY);
    } else {
        VY = Div16(Mul16(VX, CY), BX);
    }
    S.HX = VX;
    S.HY = VY;
    B.VX = VX;
    B.VY = VY;
}

//0x50A020: looks for land along its heading, up to half the way to the marker, and turns away from it, sharper the nearer the land.
void Dodge(const FLand& Grid, const FWorld& World, const FHomingWorld& Game, FBody& B, FHomingState& S, int TX, int TY) {
    int To[2] = {TX - static_cast<int>(B.X), TY - static_cast<int>(B.Y)};
    const int ToX = To[0], WasHX = S.HX;
    const int Dist = Game.Length(To);
    int Speed[2] = {S.HX, S.HY};
    int Size = Game.Length(Speed);
    int Heading = Game.Angle(Speed[0], -Speed[1]);
    const int Px = Pixel(B.X), Py = Pixel(B.Y);
    //Land close above (-1) or below (1) decides which way it turns.
    int Side = 0;
    for (int Off = 5; Off < 25 && Side == 0; Off += 5) {
        if (LandOnly(Grid, Px, Py - Off)) Side = -1;
        else if (LandOnly(Grid, Px, Py + Off)) Side = 1;
    }
    int Ahead = Dist >> 16;
    if (Ahead > LookMost) Ahead = LookMost;
    const int StepX = LookStep * static_cast<int>(TableSine(World.Sine, Heading, 0)), StepY = -LookStep * static_cast<int>(TableSine(World.Sine, Heading, 0x100));
    int LookX = static_cast<int>(B.X), LookY = static_cast<int>(B.Y);
    bool bLand = false;
    do {
        if (LandOnly(Grid, LookX >> 16, LookY >> 16)) {
            bLand = true;
            break;
        }
        LookX += StepX;
        LookY += StepY;
        Ahead -= LookCost;
    } while (Ahead > 0);
    if (bLand) {
        bool bBack;
        if (Side == 0) bBack = ToX > 0 && WasHX > 0;
        else if (WasHX > 0) bBack = Side == 1;
        else bBack = WasHX < 0 && Side == -1;
        Heading += (bBack ? -(Ahead << 16) : (Ahead << 16)) / TurnDivisor;
        Size = DodgeSpeed;
    }
    const int VX = ClampSpeed(Mul16(Size, static_cast<int>(TableSine(World.Sine, Heading, 0))));
    const int VY = ClampSpeed(-Mul16(Size, static_cast<int>(TableSine(World.Sine, Heading, 0x100))));
    S.HX = VX;
    S.HY = VY;
    B.VX = VX;
    B.VY = VY;
}

//Flies a homing weapon until it goes off; false when it leaves the map or never lands.
bool FlyHoming(const FLand& Grid, const FWorld& World, const FHomingWorld& Game, const FHoming& Weapon, Nav::FPoint From, Nav::FPoint Marker, double Aim, double Power, int Facing, FResult* Out,
               std::vector<double>* Path = nullptr) {
    if (!World.Sine || !Game.Length || !Game.Angle || Game.Width <= 0) return false;
    const FLaunch L = Launch(World, Aim, Weapon.FixedPower > 0 ? Weapon.FixedPower : Power, Facing);
    static const Nav::FBody Worm = Nav::DefaultBody();
    const FSolid Solid(Grid, From, Worm);
    FBody B;
    B.X = (static_cast<FFixed>(From.X) << 16) + static_cast<FFixed>(World.FracX * 65536) + L.DX * HomingStart;
    B.Y = (static_cast<FFixed>(From.Y) << 16) + static_cast<FFixed>(World.FracY * 65536) + L.DY * HomingStart;
    B.VX = L.VX;
    B.VY = L.VY;
    FHomingState S;
    S.Arm = Weapon.ArmMs;
    S.Time = Weapon.HomeMs;
    const int TX = Marker.X << 16, TY = Marker.Y << 16;
    for (int Frame = 1; Frame <= HomingMaxFrames; ++Frame) {
        B.VY += Game.Gravity;
        FFixed Remaining = One;
        const int Hit = Sweep(Solid, B, Remaining);
        const double X = B.X / 65536.0, Y = B.Y / 65536.0;
        if (Path) Path->insert(Path->end(), {X, Y});
        if (Hit) {
            Out->X = X;
            Out->Y = Y;
            Out->Frames = Frame;
            Out->bHomed = S.bSteering || S.Time < Weapon.HomeMs;
            Out->bTimedOut = S.Arm == 0 && S.Time == 0;
            return true;
        }
        if (Lost(Grid, World, X, Y)) return false;
        //The timer: the arm time runs out first, then each frame steers until the homing time is gone.
        if (S.Arm > 0) {
            S.Arm -= HomingTick;
            if (S.Arm < 0) S.Arm = 0;
        } else if (S.Time > 0) {
            Steer(Game, B, S, TX, TY);
            if (Weapon.bDodges) Dodge(Grid, World, Game, B, S, TX, TY);
            S.Time -= HomingTick;
            if (S.Time <= 0) {
                S.Time = 0;
                S.bSteering = false;
            }
        }
    }
    return false;
}

void TryHoming(const FLand& Grid, const FWorld& World, const FHomingWorld& Game, const FHoming& Weapon, Nav::FPoint From, Nav::FPoint Target, Nav::FPoint Marker, double Aim, double Power, int Facing,
               FTries& Tries) {
    FResult R;
    if (FlyHoming(Grid, World, Game, Weapon, From, Marker, Aim, Power, Facing, &R)) Tries.Offer(R, Target, Aim, Weapon.FixedPower > 0 ? Weapon.FixedPower : Power, Facing);
}

}

FDrop Drop(const FLand& Grid, const FWorld& World, const FDropped& Weapon, Nav::FPoint From, int Facing, std::vector<double>* Path) {
    return FlyDropped(Grid, World, Weapon, From, Facing, Path);
}

void Path(const FLand& Grid, const FWorld& World, const FWeapon& Weapon, Nav::FPoint From, double Aim, double Power, int Facing, std::vector<double>* Out) {
    FResult At[MaxFuse];
    if (Weapon.bBounces) FlyBouncing(Grid, World, From, Aim, Power, Facing, At, Out);
    else FlyContact(Grid, World, Weapon, From, Aim, Power, Facing, At, Out);
}

namespace {
//An aim for a lob at the target with nothing known of the land: halfway between straight at it and straight up, plus Raise degrees.
double GuessAim(Nav::FPoint From, Nav::FPoint Target, double Raise) {
    const double Slope = std::atan2(From.Y - Target.Y, std::fabs(Target.X - From.X)) * 180 / Pi;
    const double Aim = 0.5 + (45 + Slope / 2 + Raise) / 180;
    return std::fmax(0.3, std::fmin(0.95, Aim));
}

//A rough solve's pick: what to expect of it is the flight as aimed.
bool TakeRough(FTries& Tries, Nav::FPoint From, FResult* Out) {
    FTry* Found = Tries.Best();
    if (!Found) return false;
    *Out = Found->Result;
    Out->bRough = true;
    Out->ExpectedMiss = Out->WorstMiss = Out->Miss;
    Out->Closest = Distance(Out->X, Out->Y, From);
    return true;
}
}

bool Solve(const FLand& Grid, const FWorld& World, const FWeapon& Weapon, Nav::FPoint From, Nav::FPoint Target, const FError* Error, const FJudge* Judge, FResult* Out, ESolve Mode) {
    const double AimFrom = 0.2, AimTo = 0.98, Coarse = 0.02, Fine = 0.005, PowerStep = 0.075, PowerFine = 0.015;
    if (Mode != ESolve::Full) {
        const int Side = Target.X >= From.X ? 1 : -1;
        FTries Rough;
        if (Mode == ESolve::Guess) {
            //One flight: the lob's aim, and the power that would carry it there in still air over open ground (full power when none would).
            const double Aim = GuessAim(From, Target, 0);
            FWorld Calm = World;
            Calm.Wind = 0;
            double Power = PowerThrough(Calm, Weapon, From, Target, Aim, Side);
            if (Power < 0.03) Power = 1.0;
            FResult R;
            if (Weapon.bBounces) TryBouncing(Grid, World, From, Target, Aim, Power, Side, Rough);
            else if (FlyContact(Grid, World, Weapon, From, Aim, Power, Side, &R)) Rough.Offer(R, Target, Aim, Power, Side);
        } else if (!Weapon.bBounces) {
            for (double Aim = AimFrom; Aim <= AimTo; Aim += Coarse * 4) TryContact(Grid, World, Weapon, From, Target, Aim, Side, Rough);
        } else {
            for (double Aim = 0.3; Aim <= AimTo; Aim += Coarse * 4)
                for (double Power = 0.25; Power <= 1.0; Power += 0.25) TryBouncing(Grid, World, From, Target, Aim, Power, Side, Rough);
        }
        return TakeRough(Rough, From, Out);
    }
    if (Judge && !Judge->Rate) Judge = nullptr;
    const bool bRate = Judge || (Error && (Error->Aim > 0 || Error->Power > 0 || Error->Fuse > 0));
    const FError None;
    const FRater Rater = {Grid, World, Weapon, From, Target, Error ? *Error : None, Judge};
    int Facing = Target.X >= From.X ? 1 : -1;
    FTries Tries;
    if (!Weapon.bBounces) {
        for (double Aim = AimFrom; Aim <= AimTo; Aim += Coarse) TryContact(Grid, World, Weapon, From, Target, Aim, Facing, Tries);
    } else {
        for (double Aim = 0.3; Aim <= AimTo; Aim += Coarse)
            for (double Power = 0.1; Power <= 1.0; Power += PowerStep) TryBouncing(Grid, World, From, Target, Aim, Power, Facing, Tries);
    }
    //With an error or a judge the cheapest tries are flown again, off their aim and power under an error, and the one that comes out best wins.
    const FTry* Found = bRate ? RateBest(Tries, Rater, Coarse * 1.5, Weapon.bBounces ? PowerStep * 1.5 : 2.0) : Tries.Best();
    if (!Found) return false;
    const FTry First = *Found;
    FResult Best = Found->Result;
    //A finer look round the winner: a shell's aim, a thrown weapon's power.
    FTries Finer;
    if (!Weapon.bBounces) {
        for (double Aim = Best.Aim - Coarse + Fine; Aim < Best.Aim + Coarse; Aim += Fine) TryContact(Grid, World, Weapon, From, Target, Aim, Facing, Finer);
    } else {
        for (double Power = Best.Power - PowerStep + PowerFine; Power < Best.Power + PowerStep; Power += PowerFine)
            if (Power > 0.03 && Power <= 1.0) TryBouncing(Grid, World, From, Target, Best.Aim, Power, Facing, Finer);
    }
    Found = bRate ? RateBest(Finer, Rater, Fine * 0.5, PowerFine * 0.5) : Finer.Best();
    if (Found && Found->Beats(First)) Best = Found->Result;
    *Out = Best;
    return true;
}

void HomingPath(const FLand& Grid, const FWorld& World, const FHomingWorld& Game, const FHoming& Weapon, Nav::FPoint From, Nav::FPoint Marker, double Aim, double Power, int Facing, std::vector<double>* Out) {
    FResult R;
    FlyHoming(Grid, World, Game, Weapon, From, Marker, Aim, Power, Facing, &R, Out);
}

bool SolveHoming(const FLand& Grid, const FWorld& World, const FHomingWorld& Game, const FHoming& Weapon, Nav::FPoint From, Nav::FPoint Target, Nav::FPoint Marker, const FJudge* Judge, FResult* Out, ESolve Mode) {
    const double AimFrom = 0.05, AimTo = 1.0, Coarse = 0.025, Fine = 0.00625, PowerFrom = 0.2, PowerStep = 0.1;
    const size_t Judged = 8;
    const bool bCharged = Weapon.FixedPower <= 0;
    if (Mode != ESolve::Full) {
        //Toward the target only: one flight aimed a little over it, or a few aims and powers.
        const int Side = Target.X >= From.X ? 1 : -1;
        FTries Rough;
        if (Mode == ESolve::Guess) TryHoming(Grid, World, Game, Weapon, From, Target, Marker, GuessAim(From, Target, -25), 0.7, Side, Rough);
        else
            for (double Aim = AimFrom; Aim <= AimTo + 1e-9; Aim += Coarse * 4) {
                if (!bCharged) TryHoming(Grid, World, Game, Weapon, From, Target, Marker, Aim, 0, Side, Rough);
                else
                    for (double Power = 0.4; Power <= 1.0 + 1e-9; Power += 0.3) TryHoming(Grid, World, Game, Weapon, From, Target, Marker, Aim, Power, Side, Rough);
            }
        return TakeRough(Rough, From, Out);
    }
    if (Judge && !Judge->Rate) Judge = nullptr;
    //Both sides: a homing weapon is often best sent up and away from the land between.
    FTries Tries;
    for (int Facing = -1; Facing <= 1; Facing += 2)
        for (double Aim = AimFrom; Aim <= AimTo + 1e-9; Aim += Coarse) {
            if (!bCharged) TryHoming(Grid, World, Game, Weapon, From, Target, Marker, Aim, 0, Facing, Tries);
            else
                for (double Power = PowerFrom; Power <= 1.0 + 1e-9; Power += PowerStep) TryHoming(Grid, World, Game, Weapon, From, Target, Marker, Aim, Power, Facing, Tries);
        }
    FTry* Found = Tries.Best();
    if (!Found) return false;
    //A finer look at the aims round the winner.
    const FResult First = Found->Result;
    for (double Aim = First.Aim - Coarse + Fine; Aim < First.Aim + Coarse; Aim += Fine)
        if (Aim > 0 && Aim <= 1) TryHoming(Grid, World, Game, Weapon, From, Target, Marker, Aim, First.Power, First.Facing, Tries);
    //No flights off the aim are flown, so what to expect is the flight as aimed.
    for (FTry& T : Tries.List) {
        T.Result.ExpectedMiss = T.Result.WorstMiss = T.Result.Miss;
        T.Result.Closest = Distance(T.Result.X, T.Result.Y, From);
    }
    if (Judge) {
        //The cheapest few are rated and the highest value wins, the cheaper of equals.
        std::vector<FTry*> Order;
        for (FTry& T : Tries.List) Order.push_back(&T);
        std::sort(Order.begin(), Order.end(), [](const FTry* A, const FTry* B) { return A->Cost < B->Cost; });
        if (Order.size() > Judged) Order.resize(Judged);
        FTry* Top = nullptr;
        for (FTry* T : Order) {
            T->Result.bJudged = true;
            T->Result.Value = Judge->Rate(Judge->User, T->Result);
            if (!Top || T->Result.Value > Top->Result.Value) Top = T;
        }
        *Out = Top->Result;
        return true;
    }
    *Out = Tries.Best()->Result;
    return true;
}

}
