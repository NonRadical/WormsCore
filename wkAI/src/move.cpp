//Carries out a planned move by pressing the worm's keys, one frame at a time, and reports through a handle the script polls.
//Ground moves are walked, dropped and jumped as planned; after each one the worm's place is checked and the way planned again when it is off.
//A flight chases a point a little ahead of the worm on the planned path (the pilot first written for wkTest's flight scenario).
#include "move.h"
#include "game.h"
#include "repro.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <new>

namespace {
const char* const MoveType = "ai.move";

//Ground moves.
const int FlightTrailEvery = 4; //Frames between the places kept of a flight, for the record of one that fails.
const int DefaultWithin = 4;
const int LandWithin = 8;        //Pixels from a move's planned end that count as having made it.
const int ArriveHeight = 12;     //Most pixels above or below the target's height at the end.
const int WalkStuckFrames = 50;  //Frames without a pixel gained before the way is planned again.
const int EdgeOvershoot = 12;    //A worm still on the ground this far past a drop's start did not drop.
const int SettleFrames = 5, AirFrames = 500, JumpRetryFrames = 30;
const int MaxReplans = 6, NotReadyFrames = 150;
const int MaxSameSpot = 2; //Plans in a row from one spot before the move gives up.
const int CollectFrames = 3; //Frames a worm at rest is marked as having had input before a plan or a take-off.
const int JetStartFrames = 25;
const int MaxHoldFrames = 150;      //Frames a worm hovers at a drop point before it flies on by itself.
const float HoldGain = 0.15f;       //Speed wanted per pixel from the point held.
const float HoldSpeed = 0.8f;       //The most speed used to get back to it.
const float DropWithin = 8.0f; //Pixels from a planned drop point that count as being at it.

//Flight: how the worm is steered.
const float Ahead = 6.0f, AheadPerSpeed = 4.0f; //Pixels the chased point is ahead, and more per pixel a frame of speed.
const float Cruise = 4.0f;                      //Most pixels per frame along the path (WA caps each axis at 5).
const float SharpCornerSpeed = 0.8f;            //Speed through a sharp corner, a gentle one allows more.
const float CornerBraking = 0.1f;               //Pixels per frame per frame counted on for slowing into a corner.
const float FallSpeed = 5.5f;                   //Wanted sink on a descent: above WA's cap, so the pack stays off and the fall costs nothing.
const float FallBraking = 0.12f;                //What the up thruster is counted on to take off a fall (0.16 at best).
const float FallSide = 0.15f;                   //Sideways speed per pixel off the path while falling.
const float SlowFrom = 0.07f;                   //Speed allowed per pixel still to go, so the worm arrives slowly.
const float MinSpeed = 0.4f;
const float SideSlack = 0.15f;                  //Sideways speed error left alone.
const float GravityLead = 0.12f;                //Thrust starts this much before the worm sinks faster than wanted.
const float Arrive = 3.0f;                      //Pixels from the approach point that count as there.
const float MaxSink = 3.0f;                     //Most pixels per frame down onto the landing.
const float LineUp = 0.4f;                      //Pixels off the landing's column allowed before sinking.
const float LookAhead = 200.0f;                 //Pixels of path searched for corners to slow down for.
const float Merge = 1.5f;                       //Corners closer than this are one corner.
const int RestFrames = 25, MaxFlightFrames = 4000;
const float SideBraking = 0.15f;                //Sideways speed per frame counted on for a corner (the side thruster gives 0.2).
const float FallSteep = 3.0f;                   //A leg is fallen without thrust when it goes this many times more down than across.
const float FallNear = 6.0f;                    //It must also be this close to the path, further off the worm flies back to it.
const int StuckFrames = 8, EscapeFrames = 10, MaxEscapes = 6;
const int NoGainFrames = 40; //Frames a flight may go without getting nearer its end before a way out is tried.
const int MaxCorners = 512;

void Press(BYTE* Worm, bool bUp, bool bLeft, bool bRight) {
    Field<int>(Worm, Game::WormKeyUp) = bUp;
    Field<int>(Worm, Game::WormKeyDown) = 0;
    Field<int>(Worm, Game::WormKeyLeft) = bLeft;
    Field<int>(Worm, Game::WormKeyRight) = bRight;
}

enum class EFlight { Flying, Landed, Failed };

struct FPilot {
    float Path[MaxCorners][2];
    int PathCount = 0, Leg = 0, Flown = 0, Rested = 0;
    int Gate = -1; //A corner the worm must get to before any leg after it counts: a path that doubles back would otherwise be cut short.
    bool bLanding = false, bLinedUp = false;
    bool bUp = false; //The worm has been up at the first point's height: the take-off is over.
    bool bHoldAtGate = false; //Hover at the gate corner once there, until Release.
    float Pace = 1; //Share of the cruise speed this pilot flies at: a slow one hovers more of its fuel away than the plan counts.
    bool bHolding = false;
    int Held = 0;
    float HoldX = 0, HoldY = 0;
    float LastX = 0, LastY = 0, SeenX = 0, SeenY = 0;
    int Still = 0, EscapeLeft = 0, Escapes = 0; //Frames without moving in flight, frames left of a way out, ways out tried.
    float BestLeft = 1e9f; //The least path the worm has had left to fly.
    int SinceGain = 0;     //Frames since that last went down.
    const char* Why = "";

    void Begin(const std::vector<float>& Points) {
        *this = FPilot();
        int Count = static_cast<int>(Points.size() / 2);
        //Corners almost on top of each other are merged.
        for (int I = 0; I < Count && PathCount < MaxCorners; ++I) {
            float PX = Points[I * 2], PY = Points[I * 2 + 1];
            bool bKeep = PathCount == 0 || I >= Count - 2 || fabsf(PX - Path[PathCount - 1][0]) + fabsf(PY - Path[PathCount - 1][1]) >= Merge;
            if (!bKeep) continue;
            Path[PathCount][0] = PX;
            Path[PathCount][1] = PY;
            ++PathCount;
        }
    }

    //Finds the point of the path nearest to (X, Y) from leg From to the approach point.
    //Returns the distance and sets the leg and how far along it.
    float NearestOnPath(float X, float Y, int From, int Count, int* AtLeg, float* Along) const {
        float Best = 1e9f;
        for (int I = From; I + 1 < Count; ++I) {
            float DX = Path[I + 1][0] - Path[I][0], DY = Path[I + 1][1] - Path[I][1], Length2 = DX * DX + DY * DY;
            float T = Length2 > 0 ? ((X - Path[I][0]) * DX + (Y - Path[I][1]) * DY) / Length2 : 0;
            T = T < 0 ? 0 : T > 1 ? 1 : T;
            float PX = Path[I][0] + DX * T - X, PY = Path[I][1] + DY * T - Y, D = sqrtf(PX * PX + PY * PY);
            if (D < Best) {
                Best = D;
                *AtLeg = I;
                *Along = T;
            }
        }
        return Best;
    }

    //The share of the path still ahead of a worm at (X, Y), 0 to 1.
    float ShareLeft(float X, float Y) const {
        float Total = 0, Beyond = 0;
        for (int I = 0; I + 1 < PathCount; ++I) {
            float DX = Path[I + 1][0] - Path[I][0], DY = Path[I + 1][1] - Path[I][1], Length = sqrtf(DX * DX + DY * DY);
            Total += Length;
            if (I > Leg) Beyond += Length;
        }
        if (PathCount < 2 || Total <= 0 || bLanding) return 0;
        int Next = Leg + 1 < PathCount ? Leg + 1 : PathCount - 1;
        float DX = Path[Next][0] - X, DY = Path[Next][1] - Y;
        float Share = (Beyond + sqrtf(DX * DX + DY * DY)) / Total;
        return Share > 1 ? 1 : Share;
    }

    //The corner of the path nearest a point.
    int CornerAt(float X, float Y) const {
        int Best = 0;
        float BestDistance = 1e9f;
        for (int I = 0; I < PathCount; ++I) {
            float Distance = fabsf(Path[I][0] - X) + fabsf(Path[I][1] - Y);
            if (Distance < BestDistance) BestDistance = Distance, Best = I;
        }
        return Best;
    }

    //How fast corner I of the path may be taken: the straighter the path goes on, the faster.
    float CornerSpeed(int I, int Last) const {
        if (I >= Last) return MinSpeed;
        if (I <= 0) return Cruise * Pace;
        float AX = Path[I][0] - Path[I - 1][0], AY = Path[I][1] - Path[I - 1][1], BX = Path[I + 1][0] - Path[I][0], BY = Path[I + 1][1] - Path[I][1];
        float LengthA = sqrtf(AX * AX + AY * AY), LengthB = sqrtf(BX * BX + BY * BY), Turn = LengthA > 0 && LengthB > 0 ? (AX * BX + AY * BY) / (LengthA * LengthB) : 1;
        float Speed = Turn > 0 ? FallSpeed * Turn * Turn * Turn * Turn : 0;
        return Speed > SharpCornerSpeed ? Speed : SharpCornerSpeed;
    }

    //The most speed that still lets the worm slow down for every corner ahead, braking at Braking.
    float SpeedAllowed(int From, float ToNext, int Last, float Braking) const {
        float Allowed = 1e9f, Distance = ToNext;
        for (int I = From + 1; I <= Last && Distance < LookAhead; ++I) {
            float Through = CornerSpeed(I, Last), Speed = sqrtf(Through * Through + 2 * Braking * Distance);
            Allowed = Speed < Allowed ? Speed : Allowed;
            if (I < Last) {
                float DX = Path[I + 1][0] - Path[I][0], DY = Path[I + 1][1] - Path[I][1];
                Distance += sqrtf(DX * DX + DY * DY);
            }
        }
        return Allowed;
    }

    //How much of a wanted velocity to keep so the side thruster can still turn its sideways part into what the legs after the corners ahead need.
    float SideScale(int From, float ToNext, int Last, float WantVX, float Speed) const {
        float Distance = ToNext, Scale = 1;
        for (int I = From + 1; I <= Last && Distance < LookAhead; ++I) {
            float Across = 0, Length = 0;
            if (I < Last) {
                float DX = Path[I + 1][0] - Path[I][0], DY = Path[I + 1][1] - Path[I][1];
                Length = sqrtf(DX * DX + DY * DY);
                Across = Length > 0 ? DX / Length * Cruise * Pace : 0;
            }
            float Room = SideBraking * Distance / (Speed > 1 ? Speed : 1), Low = (Across < 0 ? Across : 0) - Room, High = (Across > 0 ? Across : 0) + Room;
            float Keep = WantVX > High ? High / WantVX : WantVX < Low ? Low / WantVX : 1;
            Scale = Keep < Scale ? Keep : Scale;
            Distance += Length;
        }
        return Scale;
    }

    //Steers toward a wanted speed: the pack pushes up or sideways, and only gravity pulls down.
    static void Steer(BYTE* Worm, float WantVX, float WantVY) {
        float VX = Field<int>(Worm, Game::EntityVX) / 65536.0f, VY = Field<int>(Worm, Game::EntityVY) / 65536.0f;
        Press(Worm, VY + GravityLead > WantVY, VX > WantVX + SideSlack, VX < WantVX - SideSlack);
    }

    EFlight Fail(const char* Reason) {
        Why = Reason;
        return EFlight::Failed;
    }

    EFlight Tick(BYTE* Worm) {
        int State = Game::State(Worm);
        float X = Field<int>(Worm, Game::EntityX) / 65536.0f, Y = Field<int>(Worm, Game::EntityY) / 65536.0f;
        if (++Flown > MaxFlightFrames) return Fail("stuck");
        //The path ends at the approach point above the landing; the last point is the landing itself.
        const int Last = PathCount - 2;
        if (!bLanding) {
            if (State != Game::StateJetpack) return Fail("fuel");
            //Pinned: thrust against land holds the worm where it is while the fuel burns.
            Still = fabsf(X - SeenX) < 0.05f && fabsf(Y - SeenY) < 0.05f ? Still + 1 : 0;
            SeenX = X;
            SeenY = Y;
            if (EscapeLeft > 0) {
                //Ways out, in turn: straight up, then no thrust at all.
                --EscapeLeft;
                Press(Worm, Escapes % 2 == 1, false, false);
                return EFlight::Flying;
            }
            if (!bHolding && Flown > 20 && Still >= StuckFrames) {
                Still = 0;
                if (fabsf(X - Path[PathCount - 1][0]) <= LandWithin && fabsf(Y - Path[PathCount - 1][1]) <= LandWithin + 4) {
                    bLanding = true;
                } else if (++Escapes > MaxEscapes) {
                    return Fail("stuck");
                } else {
                    EscapeLeft = EscapeFrames;
                    return EFlight::Flying;
                }
            }
        }
        if (!bLanding) {
            //Take-off: straight up to the first point.
            //Pushing sideways against a wall here pins the worm where it stands.
            //Only until it has been up there once: a worm sinking along a short first leg was sent back up and toward the start each time, and hovered its fuel away.
            if (Y <= Path[0][1] + 1.0f) bUp = true;
            if (!bUp && Leg == 0) {
                float Drift = Path[0][0] - X;
                Press(Worm, true, Drift < -1.5f, Drift > 1.5f);
                return EFlight::Flying;
            }
            if (Gate >= 0) {
                float GX = Path[Gate][0] - X, GY = Path[Gate][1] - Y;
                if (Leg >= Gate || GX * GX + GY * GY <= DropWithin * DropWithin) {
                    if (bHoldAtGate) {
                        bHolding = true;
                        HoldX = Path[Gate][0];
                        HoldY = Path[Gate][1];
                    }
                    Leg = Leg > Gate ? Leg : Gate;
                    Gate = -1;
                }
            }
            //Hovering over the drop point, with no sideways speed, until the script lets go.
            if (bHolding) {
                if (++Held > MaxHoldFrames) bHolding = false;
                float HVX = Field<int>(Worm, Game::EntityVX) / 65536.0f, HVY = Field<int>(Worm, Game::EntityVY) / 65536.0f;
                float WantX = (HoldX - X) * HoldGain, WantY = (HoldY - Y) * HoldGain;
                WantX = WantX > HoldSpeed ? HoldSpeed : WantX < -HoldSpeed ? -HoldSpeed : WantX;
                WantY = WantY > HoldSpeed ? HoldSpeed : WantY < -HoldSpeed ? -HoldSpeed : WantY;
                Press(Worm, HVY + GravityLead > WantY, HVX > WantX + 0.05f, HVX < WantX - 0.05f);
                return EFlight::Flying;
            }
            float Along = 0;
            float Off = NearestOnPath(X, Y, Leg, Gate >= 0 ? Gate + 1 : Last + 1, &Leg, &Along);
            //The chased point: Ahead pixels further along the path, and the distance left to its end.
            float VX = Field<int>(Worm, Game::EntityVX) / 65536.0f, VY = Field<int>(Worm, Game::EntityVY) / 65536.0f;
            float Left = 0, ToCorner = 0, CX = Path[Leg][0] + (Path[Leg + 1 > Last ? Last : Leg + 1][0] - Path[Leg][0]) * Along;
            float CY = Path[Leg][1] + (Path[Leg + 1 > Last ? Last : Leg + 1][1] - Path[Leg][1]) * Along, Room = Ahead + AheadPerSpeed * sqrtf(VX * VX + VY * VY);
            float ChaseX = CX, ChaseY = CY;
            for (int I = Leg; I < Last; ++I) {
                float AX = I == Leg ? CX : Path[I][0], AY = I == Leg ? CY : Path[I][1];
                float DX = Path[I + 1][0] - AX, DY = Path[I + 1][1] - AY, Length = sqrtf(DX * DX + DY * DY);
                if (Room > 0 && Length > 0) {
                    float Take = Room < Length ? Room : Length;
                    ChaseX = AX + DX * Take / Length;
                    ChaseY = AY + DY * Take / Length;
                    Room -= Take;
                }
                Left += Length;
                if (I == Leg) ToCorner = Length;
            }
            //No nearer the end of the path for a while: caught on a corner of land the path passes closely, so the ways out are tried.
            if (Left < BestLeft - 2.0f) BestLeft = Left, SinceGain = 0;
            else if (++SinceGain > NoGainFrames) {
                SinceGain = 0;
                if (++Escapes > MaxEscapes) return Fail("stuck");
                EscapeLeft = EscapeFrames;
                return EFlight::Flying;
            }
            float EX = Path[Last][0] - X, EY = Path[Last][1] - Y;
            float ToEnd = sqrtf(EX * EX + EY * EY);
            if (Left < Arrive && ToEnd < Arrive * 2) {
                bLanding = true;
            } else {
                float DX = ChaseX - X, DY = ChaseY - Y, Distance = sqrtf(DX * DX + DY * DY);
                //Off the path near its end the worm flies straight at the approach point, as fast as that distance allows.
                float Speed = MinSpeed + SlowFrom * (Left > ToEnd ? Left : ToEnd);
                float IntoCorner = SpeedAllowed(Leg, ToCorner, Last, CornerBraking);
                Speed = Speed > IntoCorner ? IntoCorner : Speed;
                Speed = Speed > Cruise * Pace ? Cruise * Pace : Speed;
                if (Distance < 0.01f) Distance = 0.01f;
                float WantVX = DX / Distance * Speed, WantVY = DY / Distance * Speed;
                //Slow down as a whole when the sideways speed could not be turned in time for a corner ahead.
                float Keep = SideScale(Leg, ToCorner, Last, WantVX, sqrtf(VX * VX + VY * VY));
                if (Keep * Speed < MinSpeed) Keep = MinSpeed / Speed;
                if (Keep < 1) {
                    WantVX *= Keep;
                    WantVY *= Keep;
                }
                //A leg that goes almost straight down is fallen, not flown: no thrust until it is time to brake for its end.
                float LegDX = Path[Leg + 1][0] - Path[Leg][0], LegDY = Path[Leg + 1][1] - Path[Leg][1];
                if (Leg < Last && LegDY > FallSteep * fabsf(LegDX) && Off < FallNear) {
                    float Fall = SpeedAllowed(Leg, ToCorner, Last, FallBraking);
                    WantVY = Fall > FallSpeed ? FallSpeed : Fall;
                    //Across, hold the leg's line at this height.
                    float LineX = Path[Leg][0] + LegDX * (Y + VY * 4 - Path[Leg][1]) / LegDY;
                    WantVX = (LineX - X) * FallSide + LegDX / LegDY * VY;
                    //Across, no faster than the corners ahead and the end of the path allow.
                    float Most = Speed > 1 ? Speed : 1;
                    WantVX = WantVX > Most ? Most : WantVX < -Most ? -Most : WantVX;
                }
                Steer(Worm, WantVX, WantVY);
                return EFlight::Flying;
            }
        }
        //Landing: hold the column and sink until the worm rests, then switch the pack off.
        if (State != Game::StateJetpack) return EFlight::Landed;
        //Line up over the landing's column first; then sink, slowing for the ground.
        float Off = Path[PathCount - 1][0] - X, VX = Field<int>(Worm, Game::EntityVX) / 65536.0f, VY = Field<int>(Worm, Game::EntityVY) / 65536.0f;
        if (!bLinedUp && fabsf(Off) < LineUp && fabsf(VX) < 0.25f) bLinedUp = true;
        float WantVX = Off * 0.2f, Drop = Path[PathCount - 1][1] - Y;
        float Sink = Drop > 0 ? sqrtf(MinSpeed * MinSpeed + 2 * FallBraking * Drop) : MinSpeed;
        WantVX = WantVX > 1 ? 1 : WantVX < -1 ? -1 : WantVX;
        Press(Worm, VY + GravityLead > (bLinedUp ? (Sink > MaxSink ? MaxSink : Sink) : 0.0f), VX > WantVX + 0.05f, VX < WantVX - 0.05f);
        Rested = fabsf(X - LastX) < 0.01f && fabsf(Y - LastY) < 0.01f ? Rested + 1 : 0;
        //On the ground the pack is left alone, so the wait burns nothing.
        if (Rested >= 1 && bLinedUp && Y > Path[PathCount - 1][1] - 2.0f) Press(Worm, false, false, false);
        LastX = X;
        LastY = Y;
        if (Rested >= RestFrames) {
            Press(Worm, false, false, false);
            Game::SetState(Worm, Game::StateStanding);
            return EFlight::Landed;
        }
        return EFlight::Flying;
    }
};

enum class EStatus { Running, Done, Failed, Cancelled };
enum class EPhase { Flight, Recover, Replan, Ground };

struct FMoveState {
    BYTE* Worm = nullptr;
    EStatus Status = EStatus::Running;
    const char* Reason = "";
    FMovePlan Plan;
    unsigned Drops = 0; //Nav::EDrops: the drops over the safe height a new plan may use.
    bool bReplan = true, bFreeJet = false;
    int WeaponBefore = 0; //What the worm had selected before a parachute drop.
    bool bHoldAtDrop = false; //Hover at the drop point until move:release().
    float FlightPace = 1; //FPilot::Pace for this move's flights.
    int Within = DefaultWithin;
    double Reserve = 0;
    int Face = 0;      //-1 or +1: the side to face on arrival.
    bool bFaceAt = false;
    int FaceX = 0;     //With bFaceAt: the column to face toward.
    //Progress.
    EPhase Phase = EPhase::Ground;
    int Step = 0, Sub = 0, Wait = 0, Frames = 0, Replans = 0;
    int Still = 0, LastX = 0, LastY = 0; //Frames the worm has rested on the ground without moving.
    int WalkSeenX = 0, WalkStuck = 0, WalkDir = 0, Reversals = 0;
    bool bLeftGround = false, bRetried = false;
    std::vector<int> Trail; //A jump as the game flew it: x, y and speed in 16.16 and the state, a frame at a time.
    int ReplanX = 0, ReplanY = 0, SameSpot = 0; //Where the way was last planned again, and how often in a row from there.
    int Collect = 0; //Frames left of marking the worm as having had input, so the game collects a crate it rests on or by.
    bool bCollected = false; //A take-off has had its frames of that.
    Nav::FBans Bans;       //Moves that went wrong in this move: the way is not planned through them again.
    const char* Pending = ""; //Why the move fails when no way is found after a flight went wrong.
    int FuelStart = 0, FuelUsed = 0;
    int DropCorner = -1;  //The corner of the pilot's path that is the planned drop point.
    bool bAtDrop = false; //The worm has got to it; stays set.
    FPilot Pilot;
};

FMoveState* Active = nullptr;
int ActiveRef = LUA_NOREF;

const char* StatusName(EStatus Status) {
    switch (Status) {
    case EStatus::Done: return "done";
    case EStatus::Failed: return "failed";
    case EStatus::Cancelled: return "cancelled";
    default: return "running";
    }
}

const char* StepName(int Kind) {
    switch (Kind) {
    case Nav::ELinkKind::Fall: return "drop";
    case Nav::ELinkKind::Jump: return "jump";
    case Nav::ELinkKind::JumpUp: return "high_jump";
    case Nav::ELinkKind::Backflip: return "backflip";
    case Nav::ELinkKind::LethalFall: return "lethal_drop";
    case Nav::ELinkKind::Parachute: return "parachute_drop";
    default: return "walk";
    }
}

int FramesLeft(const FMoveState& Move) {
    int Left = 0;
    //In the air by the path still ahead, since a flight can run behind its plan.
    if (Move.Phase == EPhase::Flight && Move.Sub < 2) Left += Move.Plan.FlightFrames;
    else if (Move.Phase == EPhase::Flight) Left += static_cast<int>(Move.Plan.FlightFrames * Move.Pilot.ShareLeft(Game::X(Move.Worm) + 0.5f, Game::Y(Move.Worm) + 0.5f)) + (Move.Pilot.bLanding ? RestFrames : 0);
    for (size_t I = Move.Phase == EPhase::Flight ? 0 : Move.Step; I < Move.Plan.Steps.size(); ++I) Left += Move.Plan.Steps[I].Frames;
    return Left;
}

//The move as a repro record: where the worm is, what it was doing and the whole plan.
std::string MoveJson(const FMoveState* Move, const char* Why) {
    char Text[600];
    const FMovePlan& Plan = Move->Plan;
    sprintf_s(Text, "{\"why\":\"%s\",\"at\":[%d,%d],\"state\":%d,\"target\":[%d,%d],\"frames\":%d,\"replans\":%d,\"step\":%d,\"flight\":%s,\"flying\":%s,\"steps\":[", Why, Game::X(Move->Worm),
              Game::Y(Move->Worm), Game::State(Move->Worm), Plan.Target.X, Plan.Target.Y, Move->Frames, Move->Replans, Move->Step, Plan.bFlight ? "true" : "false",
              Move->Phase == EPhase::Flight ? "true" : "false");
    std::string Out = Text;
    //What the game has for the worm, to tell a worm that cannot act from one that is blocked.
    BYTE* Worm = Move->Worm;
    sprintf_s(Text, "\"worm\":{\"turn\":%d,\"facing\":%d,\"keys\":[%d,%d],\"speed\":[%.2f,%.2f],\"weapon\":%d,\"weapons_on\":%d,\"exact\":[%.2f,%.2f]},\"seconds_left\":%.1f,\"still\":%d,",
              Field<int>(Worm, Game::WormTurn), Field<int>(Worm, Game::WormTurnSide), Field<int>(Worm, Game::WormKeyLeft), Field<int>(Worm, Game::WormKeyRight),
              Field<int>(Worm, Game::EntityVX) / 65536.0, Field<int>(Worm, Game::EntityVY) / 65536.0, Field<int>(Worm, Game::WormSelectedWeapon), Field<int>(Worm, Game::WormWeaponsEnabled),
              Field<int>(Worm, Game::EntityX) / 65536.0, Field<int>(Worm, Game::EntityY) / 65536.0, TurnSecondsLeft(), Move->Still);
    Out.insert(Out.size() - 9, Text);
    for (size_t I = 0; I < Plan.Steps.size(); ++I) {
        const FStep& S = Plan.Steps[I];
        sprintf_s(Text, "%s{\"kind\":\"%s\",\"from\":[%d,%d],\"to\":[%d,%d],\"frames\":%d}", I ? "," : "", StepName(S.Kind), S.From.X, S.From.Y, S.To.X, S.To.Y, S.Frames);
        Out += Text;
    }
    return Out + "]}";
}

//The rules and worm mask the jump was planned with.
void JumpFacts(const Nav::FMap& Map, const FWkNavObstacle*, int, void* User) {
    std::string& Out = *static_cast<std::string*>(User);
    char Text[160];
    sprintf_s(Text, ",\"gravity\":%d,\"jump_vx\":[%d,%d,%d],\"jump_vy\":[%d,%d,%d],\"body\":[", Map.Rules.Gravity, Map.Rules.JumpVx[0], Map.Rules.JumpVx[1], Map.Rules.JumpVx[2],
              Map.Rules.JumpVy[0], Map.Rules.JumpVy[1], Map.Rules.JumpVy[2]);
    Out += Text;
    for (size_t I = 0; I < Map.Body.Rows.size(); ++I) {
        sprintf_s(Text, "%s[%d,%d,%d]", I ? "," : "", Map.Body.Rows[I].Dy, Map.Body.Rows[I].Left, Map.Body.Rows[I].Right);
        Out += Text;
    }
    Out += "]";
}

//A jump as a repro record: the link, the frames the game flew and what it was planned with.
std::string JumpJson(const FMoveState* Move, const FStep& S, bool bOnPlan) {
    char Text[200];
    sprintf_s(Text, "{\"jump\":\"%s\",\"ok\":%s,\"dir\":%d,\"from\":[%d,%d],\"to\":[%d,%d],\"at\":[%d,%d],\"trail\":[", StepName(S.Kind), bOnPlan ? "true" : "false", S.Dir, S.From.X,
              S.From.Y, S.To.X, S.To.Y, Game::X(Move->Worm), Game::Y(Move->Worm));
    std::string Out = Text;
    for (size_t I = 0; I < Move->Trail.size(); ++I) Out += (I ? "," : "") + std::to_string(Move->Trail[I]);
    Out += "]";
    UseMap(JumpFacts, &Out);
    return Out + "}";
}

//A failed flight as a repro record: the path's corners and where the worm was every few frames (x, y, leg, fuel, state).
std::string FlightJson(const FMoveState* Move) {
    char Text[200];
    sprintf_s(Text, "{\"why\":\"%s\",\"at\":[%d,%d],\"target\":[%d,%d],\"flown\":%d,\"every\":%d,\"path\":[", Move->Pilot.Why, Game::X(Move->Worm), Game::Y(Move->Worm),
              Move->Plan.Target.X, Move->Plan.Target.Y, Move->Pilot.Flown, FlightTrailEvery);
    std::string Out = Text;
    for (int I = 0; I < Move->Pilot.PathCount; ++I) {
        sprintf_s(Text, "%s[%.1f,%.1f]", I ? "," : "", Move->Pilot.Path[I][0], Move->Pilot.Path[I][1]);
        Out += Text;
    }
    Out += "],\"trail\":[";
    for (size_t I = 0; I < Move->Trail.size(); ++I) Out += (I ? "," : "") + std::to_string(Move->Trail[I]);
    return Out + "]}";
}

//True in a launch that records every jump, not only the ones that go wrong: wkjumps=1 on the command line.
bool AllJumps() {
    static const bool bAll = strstr(GetCommandLineA(), "wkjumps=1") != nullptr;
    return bAll;
}

//Ends a move: lets go of the keys and drops a worm still in the air out of its jet pack unless it arrived.
//The script hears of it through the handle; on_done is called from the next ai.tick().
void Finish(FMoveState* Move, EStatus Status, const char* Reason, bool bTouchWorm) {
    if (Move->Status != EStatus::Running) return;
    Move->Status = Status;
    Move->Reason = Reason;
    if (Status == EStatus::Failed && ReproOn()) Repro("move_failed", MoveJson(Move, Reason));
    if (bTouchWorm) {
        Press(Move->Worm, false, false, false);
        if (Status != EStatus::Done && Game::Flying(Move->Worm)) Game::SetState(Move->Worm, Game::StateFalling);
    }
    Logf("move %s%s%s after %d frames at %d,%d in state 0x%X (target %d,%d)", StatusName(Status), *Reason ? ": " : "", Reason, Move->Frames, Game::X(Move->Worm),
         Game::Y(Move->Worm), Game::State(Move->Worm), Move->Plan.Target.X, Move->Plan.Target.Y);
}

//Lets go of the active move's handle.
void Release(lua_State* L) {
    if (ActiveRef != LUA_NOREF) luaL_unref(L, LUA_REGISTRYINDEX, ActiveRef);
    Active = nullptr;
    ActiveRef = LUA_NOREF;
}

void Fail(FMoveState* Move, const char* Reason) {
    Finish(Move, EStatus::Failed, Reason, true);
}

//The step in hand did not go as planned: the next plan must find another way.
void BanStep(FMoveState* Move) {
    if (Move->Step < 0 || Move->Step >= static_cast<int>(Move->Plan.Steps.size())) return;
    const FStep& S = Move->Plan.Steps[Move->Step];
    if (S.Kind == Nav::ELinkKind::Walk) return;
    Move->Bans.push_back({S.Kind, S.From.X, S.From.Y});
    Logf("move: %s from %d,%d is not used again in this move", StepName(S.Kind), S.From.X, S.From.Y);
}

void BeginReplan(FMoveState* Move, const char* Why) {
    Logf("move: %s at %d,%d; planning the way again", Why, Game::X(Move->Worm), Game::Y(Move->Worm));
    if (ReproOn()) Repro("move_replan", MoveJson(Move, Why));
    Press(Move->Worm, false, false, false);
    Move->Phase = EPhase::Replan;
    Move->Wait = 0;
    Move->Collect = CollectFrames;
}

//A worm that came down on a crate rests on it without collecting it (the game wants an input first), higher than any ground the nav data has.
//True while the worm is being marked as having had input; the crate then goes and the worm drops to the ground.
bool Collecting(FMoveState* Move) {
    if (Move->Collect <= 0) return false;
    --Move->Collect;
    Field<int>(Move->Worm, Game::WormHadInput) = 1;
    Move->Still = 0;
    return true;
}

//Presses the jump key for a jump link.
//The 60 degree jump goes the way the worm faces; the 80 degree one is WA's backward jump (the key twice), so the worm faces away from where it is going.
//The backflip is the jump-up key twice, and also goes backward.
void PressJump(BYTE* Worm, const FStep& S) {
    bool bFlip = S.Kind == Nav::ELinkKind::Backflip;
    bool bBackward = bFlip || S.Kind == Nav::ELinkKind::JumpUp;
    Field<int>(Worm, Game::WormTurnSide) = bBackward ? -S.Dir : S.Dir;
    Game::Message(Worm, bFlip ? Game::MessageJumpUp : Game::MessageJump);
    if (Game::State(Worm) != Game::StateJumpPrepare) return;
    if (bFlip) Field<int>(Worm, Game::WormJumpFlip) = 1;
    else if (bBackward) Field<int>(Worm, Game::WormJumpKind) = -1;
}

void NextStep(FMoveState* Move) {
    ++Move->Step;
    Move->Sub = Move->Wait = Move->WalkStuck = Move->WalkDir = Move->Reversals = 0;
    Move->bLeftGround = Move->bRetried = false;
}

//Walks toward a column; true once the worm stands on it.
//False with *bOff set when the worm left the ground or makes no headway.
bool WalkTo(FMoveState* Move, int TargetX, bool* bOff) {
    BYTE* Worm = Move->Worm;
    int X = Game::X(Worm), Dx = TargetX - X;
    if (!Game::Grounded(Worm)) {
        *bOff = true;
        return false;
    }
    //Steps can pass a column: after a few turns back and forth the next column counts.
    if (Dx == 0 || (abs(Dx) <= 1 && Move->Reversals >= 3)) {
        Press(Worm, false, false, false);
        Move->WalkDir = Move->Reversals = Move->WalkStuck = 0;
        return true;
    }
    int Dir = Dx < 0 ? -1 : 1;
    if (Move->WalkDir && Dir != Move->WalkDir) ++Move->Reversals;
    Move->WalkDir = Dir;
    //The game's own walk message, as a player's key sends it each frame: only a worm that has had an input message collects the crates it walks into (worm+0x154).
    Game::Message(Worm, Dir < 0 ? Game::MessageWalkLeft : Game::MessageWalkRight);
    Press(Worm, false, Dir < 0, Dir > 0);
    Move->WalkStuck = X == Move->WalkSeenX ? Move->WalkStuck + 1 : 0;
    Move->WalkSeenX = X;
    if (Move->WalkStuck > WalkStuckFrames) *bOff = true;
    return false;
}

void GroundFrame(FMoveState* Move) {
    BYTE* Worm = Move->Worm;
    int X = Game::X(Worm), Y = Game::Y(Worm);
    const Nav::FPoint Target = Move->Plan.Target;
    if (Move->Step >= static_cast<int>(Move->Plan.Steps.size())) {
        Press(Worm, false, false, false);
        if (Move->Still < SettleFrames) {
            if (++Move->Wait > AirFrames) Fail(Move, "stuck");
            return;
        }
        int Within = Move->Within > 1 ? Move->Within : 1;
        if (abs(X - Target.X) > Within || abs(Y - Target.Y) > ArriveHeight) return BeginReplan(Move, "not at the target after the last move");
        int Face = Move->bFaceAt ? (Move->FaceX < X ? -1 : 1) : Move->Face;
        if (Face) Field<int>(Worm, Game::WormTurnSide) = Face;
        return Finish(Move, EStatus::Done, "", true);
    }
    const FStep& S = Move->Plan.Steps[Move->Step];
    bool bOff = false;
    if (S.Kind == Nav::ELinkKind::Walk) {
        if (WalkTo(Move, S.To.X, &bOff)) NextStep(Move);
        else if (bOff) Move->Phase = EPhase::Recover, Move->Wait = 0;
        return;
    }
    if (Move->Sub == 0) {
        //Get to where the move starts, and stand still there.
        if (!WalkTo(Move, S.From.X, &bOff)) {
            if (bOff) Move->Phase = EPhase::Recover, Move->Wait = 0;
            return;
        }
        if (Game::State(Worm) == Game::StateWalking || Move->Still < 3) return;
        Move->Sub = 1;
        Move->Wait = 0;
        Move->Trail.clear();
        if (Nav::IsJump(S.Kind)) {
            PressJump(Worm, S);
        }
        if (S.Kind == Nav::ELinkKind::Parachute) {
            //Selected is enough: the game opens it when the fall gets fast.
            const int Ammo = Game::Ammo(Worm, Game::WeaponParachute);
            if (Ammo == 0) {
                BanStep(Move);
                Move->Pending = "no_parachute";
                return BeginReplan(Move, "no parachute");
            }
            Move->WeaponBefore = Field<int>(Worm, Game::WormSelectedWeapon);
            Game::SelectWeapon(Worm, Game::WeaponParachute, Ammo);
        }
        return;
    }
    ++Move->Wait;
    if (Nav::IsJump(S.Kind) && Move->Trail.size() < 5 * 400) {
        const int Row[5] = {Field<int>(Worm, Game::EntityX), Field<int>(Worm, Game::EntityY), Field<int>(Worm, Game::EntityVX), Field<int>(Worm, Game::EntityVY), Game::State(Worm)};
        Move->Trail.insert(Move->Trail.end(), Row, Row + 5);
    }
    const bool bChute = S.Kind == Nav::ELinkKind::Parachute;
    bool bDrop = S.Kind == Nav::ELinkKind::Fall || S.Kind == Nav::ELinkKind::LethalFall || bChute;
    if (!Game::Grounded(Worm)) Move->bLeftGround = true;
    if (!Move->bLeftGround) {
        if (bDrop) {
            //Walk off the edge.
            Press(Worm, false, S.Dir < 0, S.Dir > 0);
            if (abs(X - S.From.X) > EdgeOvershoot || Move->Wait > WalkStuckFrames) {
                BanStep(Move);
                BeginReplan(Move, "the drop did not start");
            }
        } else if (Move->Wait > JumpRetryFrames) {
            //The jump key was not taken: once more, then plan again.
            if (Move->bRetried) {
                BanStep(Move);
                return BeginReplan(Move, "the jump did not start");
            }
            Move->bRetried = true;
            Move->Wait = 0;
            PressJump(Worm, S);
        }
        return;
    }
    Press(Worm, false, false, false);
    if (Move->Still < SettleFrames) {
        if (Move->Wait > AirFrames + (bChute ? S.Frames : 0)) Fail(Move, "stuck");
        return;
    }
    if (bChute) {
        Logf("move: parachute drop came down at %d,%d after %d frames (planned %d,%d in %d)", X, Y, Move->Wait, S.To.X, S.To.Y, S.Frames);
        if (Move->WeaponBefore > 0 && Move->WeaponBefore != Game::WeaponParachute) {
            const int Ammo = Game::Ammo(Worm, Move->WeaponBefore);
            if (Ammo != 0) Game::SelectWeapon(Worm, Move->WeaponBefore, Ammo);
        }
    }
    const bool bOnPlan = abs(X - S.To.X) <= LandWithin && abs(Y - S.To.Y) <= LandWithin;
    if (Nav::IsJump(S.Kind) && ReproOn() && (!bOnPlan || AllJumps())) Repro("jump", JumpJson(Move, S, bOnPlan));
    if (!bOnPlan) {
        Logf("move: %s from %d,%d planned to %d,%d", StepName(S.Kind), S.From.X, S.From.Y, S.To.X, S.To.Y);
        BanStep(Move);
        return BeginReplan(Move, "came down away from the planned landing");
    }
    NextStep(Move);
}

void FlightFrame(FMoveState* Move) {
    BYTE* Worm = Move->Worm;
    if (Move->Sub == 0) {
        //Take off from rest.
        if (!Game::Grounded(Worm) || Move->Still < 3) {
            if (++Move->Wait > AirFrames) Fail(Move, "stuck");
            return;
        }
        //A crate under the worm would be collected by the fire press and take the worm's footing as the pack lights.
        if (!Move->bCollected) {
            Move->bCollected = true;
            Move->Collect = CollectFrames;
        }
        if (Collecting(Move)) return;
        if (Move->bFreeJet) {
            Game::SetState(Worm, Game::StateJetpack);
        } else {
            int Ammo = Game::Ammo(Worm, Game::WeaponJetPack);
            if (Ammo == 0) return Fail(Move, "no_jetpack");
            Game::SelectWeapon(Worm, Game::WeaponJetPack, Ammo);
            Field<int>(Worm, Game::WormWeaponsEnabled) = 1;
            Game::Message(Worm, Game::MessageFire);
        }
        Move->Sub = 1;
        Move->Wait = 0;
        return;
    }
    if (Move->Sub == 1) {
        if (!Game::Flying(Worm)) {
            if (++Move->Wait > JetStartFrames) Fail(Move, "no_jetpack");
            return;
        }
        Move->FuelStart = Field<int>(Worm, Game::WormFuel);
        Move->Pilot.Begin(Move->Plan.Flight);
        Move->Pilot.Pace = Move->FlightPace;
        Move->Trail.clear();
        if (Move->Plan.bDrop) {
            Move->DropCorner = Move->Pilot.CornerAt(Move->Plan.DropX, Move->Plan.DropY);
            if (Move->DropCorner > 0 && Move->DropCorner < Move->Pilot.PathCount - 2) {
                Move->Pilot.Gate = Move->DropCorner;
                Move->Pilot.bHoldAtGate = Move->bHoldAtDrop;
            }
        }
        Move->Sub = 2;
        Logf("move: jet pack on, fuel %.2f, %d corners", Move->FuelStart / 65536.0, Move->Pilot.PathCount);
    }
    EFlight Result = Move->Pilot.Tick(Worm);
    if (Move->Pilot.Flown % FlightTrailEvery == 0 && Move->Trail.size() < 5 * 400) {
        const int Row[5] = {Field<int>(Worm, Game::EntityX) >> 16, Field<int>(Worm, Game::EntityY) >> 16, Move->Pilot.Leg, Field<int>(Worm, Game::WormFuel) >> 16, Game::State(Worm)};
        Move->Trail.insert(Move->Trail.end(), Row, Row + 5);
    }
    if (Game::Flying(Worm)) Move->FuelUsed = abs(Move->FuelStart - Field<int>(Worm, Game::WormFuel));
    if (Move->Plan.bDrop && !Move->bAtDrop) {
        float DX = Field<int>(Worm, Game::EntityX) / 65536.0f - Move->Plan.DropX, DY = Field<int>(Worm, Game::EntityY) / 65536.0f - Move->Plan.DropY;
        Move->bAtDrop = Move->Pilot.Gate < 0 && (Move->Pilot.Leg >= Move->DropCorner || sqrtf(DX * DX + DY * DY) <= DropWithin);
        if (Move->bAtDrop) Logf("move: at the drop point after %d frames, %d frames left", Move->Pilot.Flown, FramesLeft(*Move));
    }
    if (Result == EFlight::Flying) return;
    Press(Worm, false, false, false);
    Move->Sub = Move->Wait = 0;
    if (Result == EFlight::Failed) {
        //Come down where the worm is and go on by ground when a way is left.
        Logf("move: the flight failed (%s) after %d frames at %d,%d", Move->Pilot.Why, Move->Pilot.Flown, Game::X(Worm), Game::Y(Worm));
        if (ReproOn()) Repro("flight_failed", FlightJson(Move));
        if (Game::Flying(Worm)) Game::SetState(Worm, Game::StateFalling);
        Move->Pending = Move->Pilot.Why;
        Move->Plan.Steps.clear();
        Move->Phase = EPhase::Recover;
        return;
    }
    Logf("move: landed after %d frames at %d,%d (planned %d,%d), fuel used %.2f (planned %.2f)", Move->Pilot.Flown, Game::X(Worm), Game::Y(Worm), Move->Plan.Landing.X,
         Move->Plan.Landing.Y, Move->FuelUsed / 65536.0, Move->Plan.FlightFuel / 65536.0);
    Move->Step = 0;
    bool bOnPlan = abs(Game::X(Worm) - Move->Plan.Landing.X) <= LandWithin && abs(Game::Y(Worm) - Move->Plan.Landing.Y) <= LandWithin;
    Move->Phase = bOnPlan ? EPhase::Ground : EPhase::Recover;
}

void Tick(FMoveState* Move) {
    BYTE* Worm = Move->Worm;
    int State = Game::State(Worm), X = Game::X(Worm), Y = Game::Y(Worm);
    ++Move->Frames;
    Move->Still = Game::Grounded(Worm) && X == Move->LastX && Y == Move->LastY ? Move->Still + 1 : 0;
    Move->LastX = X;
    Move->LastY = Y;
    //Thrown by a blast, dying, drowning, frozen or dead.
    //A tumble alone is not counted (a slide down a slope is one too), nor is 0x88, which a worm walking off an edge goes through.
    if ((State >= Game::StateHit && State <= Game::StateDead)) return Fail(Move, "hurt");
    if (Move->Reserve > 0) {
        double Left = TurnSecondsLeft();
        if (Left >= 0 && Left - Move->Reserve < FramesLeft(*Move) / 50.0) return Fail(Move, "late");
    }
    switch (Move->Phase) {
    case EPhase::Flight:
        return FlightFrame(Move);
    case EPhase::Ground:
        return GroundFrame(Move);
    case EPhase::Recover:
        //Off the plan: wait until the worm stands somewhere.
        Press(Worm, false, false, false);
        if (Move->Still >= SettleFrames) BeginReplan(Move, "off the planned way");
        else if (++Move->Wait > AirFrames) Fail(Move, "stuck");
        return;
    case EPhase::Replan: {
        Press(Worm, false, false, false);
        if (Collecting(Move)) return;
        if (Move->Still < 3 && ++Move->Wait <= AirFrames) return;
        if (!Move->bReplan || Move->Replans >= MaxReplans) return Fail(Move, *Move->Pending ? Move->Pending : Move->bReplan ? "stuck" : "blocked");
        //Planning again from the very spot of the last plan got the worm nowhere: more of the same will not either.
        if (Move->Replans > 0 && X == Move->ReplanX && Y == Move->ReplanY && ++Move->SameSpot >= MaxSameSpot) return Fail(Move, *Move->Pending ? Move->Pending : "stuck");
        if (X != Move->ReplanX || Y != Move->ReplanY) Move->SameSpot = 0;
        Move->ReplanX = X;
        Move->ReplanY = Y;
        FMovePlan Again;
        //A parachute used up on the way is not planned with again.
        if (Game::Ammo(Worm, Game::WeaponParachute) == 0) Move->Drops &= ~static_cast<unsigned>(Nav::EDrops::Parachute);
        int Result = PlanGround(X, Y, Move->Plan.Target.X, Move->Plan.Target.Y, Move->Drops, &Again, &Move->Bans);
        if (Result == 1) {
            //The data is behind the land: try again next frame.
            if (++Move->Wait > NotReadyFrames) Fail(Move, "blocked");
            return;
        }
        if (Result == 2) return Fail(Move, *Move->Pending ? Move->Pending : "blocked");
        ++Move->Replans;
        Move->Plan.Steps = Again.Steps;
        Move->Step = -1;
        NextStep(Move);
        Move->Phase = EPhase::Ground;
        Logf("move: %d moves from %d,%d", static_cast<int>(Again.Steps.size()), X, Y);
        return;
    }
    }
}

FMoveState* NewMove(lua_State* L, int OptionsIndex) {
    if (OptionsIndex) OptionsIndex = lua_absindex(L, OptionsIndex);
    //A new request ends the move in progress.
    if (Active) Finish(Active, EStatus::Cancelled, "replaced", true);
    Release(L);
    FMoveState* Move = new (lua_newuserdatauv(L, sizeof(FMoveState), 1)) FMoveState;
    luaL_setmetatable(L, MoveType);
    if (OptionsIndex && lua_istable(L, OptionsIndex)) {
        if (lua_getfield(L, OptionsIndex, "within") == LUA_TNUMBER) Move->Within = static_cast<int>(lua_tonumber(L, -1));
        if (lua_getfield(L, OptionsIndex, "reserve_seconds") == LUA_TNUMBER) Move->Reserve = lua_tonumber(L, -1);
        if (lua_getfield(L, OptionsIndex, "replan") == LUA_TBOOLEAN) Move->bReplan = lua_toboolean(L, -1) != 0;
        lua_getfield(L, OptionsIndex, "free_jetpack");
        Move->bFreeJet = lua_toboolean(L, -1) != 0;
        lua_getfield(L, OptionsIndex, "face");
        int FaceY = 0;
        if (lua_type(L, -1) == LUA_TSTRING) Move->Face = strcmp(lua_tostring(L, -1), "left") == 0 ? -1 : 1;
        else Move->bFaceAt = ToPosition(L, -1, &Move->FaceX, &FaceY);
        lua_getfield(L, OptionsIndex, "hold_at_drop");
        Move->bHoldAtDrop = lua_toboolean(L, -1) != 0;
        if (lua_getfield(L, OptionsIndex, "flight_speed") == LUA_TNUMBER) Move->FlightPace = static_cast<float>(std::min(1.0, std::max(0.3, lua_tonumber(L, -1))));
        lua_pop(L, 7);
        if (lua_getfield(L, OptionsIndex, "on_done") == LUA_TFUNCTION) lua_setiuservalue(L, -2, 1);
        else lua_pop(L, 1);
    }
    Active = Move;
    lua_pushvalue(L, -1);
    ActiveRef = luaL_ref(L, LUA_REGISTRYINDEX);
    return Move;
}

int MoveGc(lua_State* L) {
    static_cast<FMoveState*>(luaL_checkudata(L, 1, MoveType))->~FMoveState();
    return 0;
}

//move:cancel(): stops the move; the worm settles where it is and on_done is not called.
int MoveCancel(lua_State* L) {
    FMoveState* Move = static_cast<FMoveState*>(luaL_checkudata(L, 1, MoveType));
    Finish(Move, EStatus::Cancelled, "", true);
    if (Move == Active) Release(L);
    return 0;
}

//move:release(): ends the hover at the drop point; the flight goes on.
int MoveRelease(lua_State* L) {
    FMoveState* Move = static_cast<FMoveState*>(luaL_checkudata(L, 1, MoveType));
    Move->Pilot.bHoldAtGate = false;
    Move->Pilot.bHolding = false;
    return 0;
}

int MoveIndex(lua_State* L) {
    FMoveState* Move = static_cast<FMoveState*>(luaL_checkudata(L, 1, MoveType));
    const char* Key = luaL_checkstring(L, 2);
    bool bRunning = Move->Status == EStatus::Running;
    if (strcmp(Key, "status") == 0) lua_pushstring(L, StatusName(Move->Status));
    else if (strcmp(Key, "reason") == 0 && *Move->Reason) lua_pushstring(L, Move->Reason);
    else if (strcmp(Key, "running") == 0) lua_pushboolean(L, bRunning);
    else if (strcmp(Key, "flying") == 0) lua_pushboolean(L, bRunning && Move->Phase == EPhase::Flight && Move->Sub == 2);
    else if (strcmp(Key, "frames") == 0) lua_pushinteger(L, Move->Frames);
    else if (strcmp(Key, "frames_left") == 0) lua_pushinteger(L, bRunning ? FramesLeft(*Move) : 0);
    else if (strcmp(Key, "fuel_used") == 0) lua_pushnumber(L, Move->FuelUsed / 65536.0);
    else if (strcmp(Key, "replans") == 0) lua_pushinteger(L, Move->Replans);
    else if (strcmp(Key, "cancel") == 0) lua_pushcfunction(L, MoveCancel);
    else if (strcmp(Key, "at_drop") == 0) lua_pushboolean(L, Move->bAtDrop);
    else if (strcmp(Key, "has_parachute_drop") == 0) {
        bool bHas = false;
        for (const FStep& S : Move->Plan.Steps) bHas = bHas || S.Kind == Nav::ELinkKind::Parachute;
        lua_pushboolean(L, bHas);
    }
    else if (strcmp(Key, "holding") == 0) lua_pushboolean(L, bRunning && Move->Pilot.bHolding);
    else if (strcmp(Key, "release") == 0) lua_pushcfunction(L, MoveRelease);
    else if (strcmp(Key, "drop") == 0 && Move->Plan.bDrop) {
        lua_createtable(L, 0, 2);
        lua_pushinteger(L, static_cast<int>(Move->Plan.DropX));
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, static_cast<int>(Move->Plan.DropY));
        lua_setfield(L, -2, "y");
    }
    else if (strcmp(Key, "target") == 0) {
        lua_createtable(L, 0, 2);
        lua_pushinteger(L, Move->Plan.Target.X);
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, Move->Plan.Target.Y);
        lua_setfield(L, -2, "y");
    } else if (strcmp(Key, "step") == 0) {
        //What the worm is doing now: {kind, index, count}; kind is "flight" in the air.
        bool bFlight = Move->Phase == EPhase::Flight;
        int Count = static_cast<int>(Move->Plan.Steps.size()) + (Move->Plan.bFlight ? 1 : 0);
        int Index = bFlight ? 1 : Move->Step + 1 + (Move->Plan.bFlight ? 1 : 0);
        if (!bRunning || (!bFlight && Move->Step >= static_cast<int>(Move->Plan.Steps.size()))) {
            lua_pushnil(L);
            return 1;
        }
        lua_createtable(L, 0, 3);
        lua_pushstring(L, bFlight ? "flight" : StepName(Move->Plan.Steps[Move->Step].Kind));
        lua_setfield(L, -2, "kind");
        lua_pushinteger(L, Index);
        lua_setfield(L, -2, "index");
        lua_pushinteger(L, Count);
        lua_setfield(L, -2, "count");
    } else lua_pushnil(L);
    return 1;
}
}

int MoveFramesLeft(BYTE* Worm) {
    return Active && Active->Status == EStatus::Running && Active->Worm == Worm ? FramesLeft(*Active) : -1;
}

int StartMove(lua_State* L, BYTE* Worm, const FMovePlan& Plan, unsigned Drops, int OptionsIndex) {
    FMoveState* Move = NewMove(L, OptionsIndex);
    Move->Worm = Worm;
    Move->Plan = Plan;
    Move->Drops = Drops;
    Move->Phase = Plan.bFlight ? EPhase::Flight : EPhase::Ground;
    Move->LastX = Game::X(Worm);
    Move->LastY = Game::Y(Worm);
    Logf("move from %d,%d to %d,%d: %s%d ground moves, about %d frames", Move->LastX, Move->LastY, Plan.Target.X, Plan.Target.Y, Plan.bFlight ? "a flight and " : "",
         static_cast<int>(Plan.Steps.size()), FramesLeft(*Move));
    for (const FStep& S : Plan.Steps) Logf("  %s %d,%d -> %d,%d (%d frames)", StepName(S.Kind), S.From.X, S.From.Y, S.To.X, S.To.Y, S.Frames);
    return 1;
}

int FailedMove(lua_State* L, const char* Reason, int OptionsIndex) {
    //It stays the active move until the next ai.tick(), which calls on_done for it.
    FMoveState* Move = NewMove(L, OptionsIndex);
    Move->Status = EStatus::Failed;
    Move->Reason = Reason;
    return 1;
}

void MoveFrame(BYTE* Worm) {
    FMoveState* Move = Active;
    if (!Move || Move->Status != EStatus::Running) return;
    //The turn went to another worm.
    if (Move->Worm != Worm) return Finish(Move, EStatus::Failed, "turn_over", false);
    Tick(Move);
}

void MoveTick(lua_State* L) {
    if (!Active || Active->Status == EStatus::Running) return;
    bool bTell = Active->Status != EStatus::Cancelled;
    lua_rawgeti(L, LUA_REGISTRYINDEX, ActiveRef);
    Release(L);
    if (bTell && lua_getiuservalue(L, -1, 1) == LUA_TFUNCTION) {
        lua_pushvalue(L, -2);
        lua_call(L, 1, 0);
    }
    lua_settop(L, 0);
}

void MoveReset() {
    Active = nullptr;
    ActiveRef = LUA_NOREF;
}

void OpenMove(lua_State* L) {
    luaL_newmetatable(L, MoveType);
    lua_pushcfunction(L, MoveGc);
    lua_setfield(L, -2, "__gc");
    lua_pushcfunction(L, MoveIndex);
    lua_setfield(L, -2, "__index");
    lua_pop(L, 1);
}
