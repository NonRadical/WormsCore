//The turn UI: our own match clock, turn timer and worm health bars, drawn in the fixed-size layer's overlay.
//WA's timers at the bottom left are not drawn; the turn's times are read from the game and shown at the top of the window.
//A worm's health label becomes a bar with the number at its left, on one plate.
//Needs the fixed-size layer and our font (see fixed.cpp, font.cpp); without them WA's own pieces stay.
#include "internal.h"
#include "../../common/settings.h"
#include <d3d9.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
//WA.exe 3.8.1, as linked at 0x400000.
const DWORD SessionAddress = 0x7A0884, PaletteAddress = 0x8AC8C8;
const DWORD SessionRuntimeOffset = 0xA0, RuntimeRootOffset = 0x8, RuntimeWorldOffset = 0x488;
const DWORD RootTurnMsOffset = 0x18C, RootRetreatMsOffset = 0x178; //Milliseconds left of the turn, and of the retreat once a weapon use starts it.
const DWORD WormTurnOffset = 0x104; //Not 0 in the worm whose turn it is.
const DWORD WorldFrameOffset = 0x5CC; //Frames of the match so far, the count WA's own clock shows.
const int FramesPerSecond = 50;

//Layout, in window pixels.
const float Margin = 8;
const float Corner = 4, TimerCorner = 6; //Radius of the plates' corners.
const DWORD PlateColor = 0xFF000000, TextColor = 0xFFFFFFFF, LowColor = 0xFFFF4040, RetreatColor = 0xFFFFD040;
const float ClockHeight = 21; //Match clock, top right.
const float ClockPad = 8;
const float TimerHeight = 32; //Turn timer, top middle.
const float TimerPad = 9, TimerGap = 8;
const float TimerTighten = 2; //Pixels the timer's digits stand closer than a full cell.
const DWORD FadedAlpha = 0x48; //The timer's leading 0.
const float RingRadius = 10, RingThickness = 5.5f;
const int RingSteps = 48;
const DWORD RingBackColor = 0x38FFFFFF;
const int LowSeconds = 5; //The turn timer turns red from here down.
const float BarPlateH = 17, BarWidth = 34; //Health plate over a worm: the height of WA's label, and the bar's own length.
const float BarPad = 5, BarGap = 4, BarHeight = 5, BarBorder = 1;
const float BarBorderShade = 0.55f, BarBackShade = 0.25f;
const float FuelPlateH = 21, FuelPad = 5, FuelGap = 5; //Jet pack fuel plate over the flying worm.
const float FuelRingRadius = 6.5f, FuelRingThickness = 4;
const int FullHealth = 100; //A bar is full at this health, or at the most the worm has had when that is more.

const float NamePlateH = 17, NamePad = 7; //Name plate over a worm, the height of WA's label.

//One worm's labels this frame: its name plate and its health plate.
struct FBar { BYTE* Entity; bool bTurn, bName, bHealth; float NameX, NameY, X, Y; int Health, Most; BYTE NameColor, Color; char Name[64]; };
const int MaxBars = 64;
FBar Bars[MaxBars];
int BarCount = 0;

//The most health each worm has had this match.
struct FMost { BYTE* Entity; int Health; };
FMost Mosts[MaxBars];

//The jet pack fuel label of this frame, and the most fuel seen since it came up.
struct FFuel { float X, Y; int Fuel; BYTE Color; bool bShown; };
FFuel Fuel = {};
int FuelTop = 0;

int MostCount = 0;
void* MostSession = nullptr;

bool bOff = false, bTimersHidden = false;
//The clocks as read when WA drew the frame: when the overlay draws, a match that ended has freed its entities.
struct FClocks { bool bRead; DWORD Tick; int Frames, TurnMs, RetreatMs; } Clocks = {};
const DWORD ClocksLastMs = 250; //Clocks older than this are not drawn.
int TimersSite = -1;
int ClockTop = 0; //The clock the ring is full at, in milliseconds.
int ClockLast = 0;
bool bWasRetreat = false;

template <class T> T& Field(void* Base, DWORD Offset) {
    return *reinterpret_cast<T*>(static_cast<BYTE*>(Base) + Offset);
}

BYTE* Runtime() {
    BYTE* Session = *reinterpret_cast<BYTE**>(SessionAddress + Delta);
    return Session ? Field<BYTE*>(Session, SessionRuntimeOffset) : nullptr;
}

DWORD Shade(DWORD Color, float Share) {
    DWORD R = static_cast<DWORD>(((Color >> 16) & 0xFF) * Share), G = static_cast<DWORD>(((Color >> 8) & 0xFF) * Share), B = static_cast<DWORD>((Color & 0xFF) * Share);
    return 0xFF000000 | (R << 16) | (G << 8) | B;
}

//Digits all take the width of the widest, so a number does not shift as it counts; a colon takes half.
float CellWidth(float BoxH) {
    float Widest = 0;
    for (char Digit = '0'; Digit <= '9'; ++Digit) {
        const char One[2] = {Digit, 0};
        float W = FontWidth(One, BoxH);
        if (W > Widest) Widest = W;
    }
    return static_cast<float>(static_cast<int>(Widest + 1.5f));
}

float MonoWidth(const char* Text, float Cell) {
    float W = 0;
    for (const char* C = Text; *C; ++C) W += *C == ':' ? Cell / 2 : Cell;
    return W;
}

void Mono(IDirect3DDevice9* Device, const char* Text, float X, float Y, float BoxH, float Cell, DWORD Color) {
    const float Wide = 40; //A box wide enough that the font never squeezes one character.
    for (const char* C = Text; *C; ++C) {
        float W = *C == ':' ? Cell / 2 : Cell;
        const char One[2] = {*C, 0};
        if (*C != ' ') FontLine(Device, One, X + W / 2 - Wide / 2, Y, Wide, BoxH, Color);
        X += W;
    }
}

//A ring from 12 o'clock clockwise over Share of the circle, with soft edges.
void Ring(IDirect3DDevice9* Device, float CX, float CY, float Radius, float Thickness, float Share, DWORD Color) {
    if (Share <= 0) return;
    if (Share > 1) Share = 1;
    static FShapePoint Points[RingSteps * 18];
    const float Outer = Radius, Inner = Radius - Thickness, Soft = 0.5f;
    const float Radii[4] = {Inner - Soft, Inner + Soft, Outer - Soft, Outer + Soft};
    const DWORD Clear = Color & 0x00FFFFFF, Colors[4] = {Clear, Color, Color, Clear};
    int Steps = static_cast<int>(RingSteps * Share + 0.999f), Used = 0;
    for (int I = 0; I < Steps; ++I) {
        float A0 = 6.2831853f * I / RingSteps, A1 = 6.2831853f * (I + 1) / RingSteps;
        if (A1 > 6.2831853f * Share) A1 = 6.2831853f * Share;
        float S0 = sinf(A0), C0 = -cosf(A0), S1 = sinf(A1), C1 = -cosf(A1);
        for (int Band = 0; Band < 3; ++Band) {
            float R0 = Radii[Band], R1 = Radii[Band + 1];
            DWORD K0 = Colors[Band], K1 = Colors[Band + 1];
            FShapePoint* P = Points + Used;
            P[0] = {CX + S0 * R0, CY + C0 * R0, K0};
            P[1] = {CX + S0 * R1, CY + C0 * R1, K1};
            P[2] = {CX + S1 * R0, CY + C1 * R0, K0};
            P[3] = P[2];
            P[4] = P[1];
            P[5] = {CX + S1 * R1, CY + C1 * R1, K1};
            Used += 6;
        }
    }
    FontShape(Device, Points, Used / 3);
}

int& MostOf(BYTE* Entity) {
    void* Session = *reinterpret_cast<void**>(SessionAddress + Delta);
    if (Session != MostSession) {
        MostSession = Session;
        MostCount = 0;
    }
    for (int I = 0; I < MostCount; ++I)
        if (Mosts[I].Entity == Entity) return Mosts[I].Health;
    if (MostCount == MaxBars) MostCount = 0;
    Mosts[MostCount] = {Entity, FullHealth};
    return Mosts[MostCount++].Health;
}

FBar* BarOf(BYTE* Entity) {
    for (int I = 0; I < BarCount; ++I)
        if (Bars[I].Entity == Entity) return &Bars[I];
    if (BarCount >= MaxBars) return nullptr;
    Bars[BarCount] = {};
    Bars[BarCount].Entity = Entity;
    //Read now: when the overlay draws, a match that ended has freed its worms.
    Bars[BarCount].bTurn = Field<int>(Entity, WormTurnOffset) != 0;
    return &Bars[BarCount++];
}

DWORD PaletteColor(BYTE Index) {
    const PALETTEENTRY& P = reinterpret_cast<const PALETTEENTRY*>(PaletteAddress + Delta)[Index];
    return 0xFF000000 | (P.peRed << 16) | (P.peGreen << 8) | P.peBlue;
}

void DrawBar(IDirect3DDevice9* Device, const FBar& B, float Cell) {
    if (B.bName) {
        DWORD Color = PaletteColor(B.NameColor);
        float W = static_cast<float>(static_cast<int>(FontWidth(B.Name, NamePlateH) + 2 * NamePad + 0.5f));
        float X = static_cast<float>(static_cast<int>(B.NameX - W / 2)), Y = static_cast<float>(static_cast<int>(B.NameY - NamePlateH / 2));
        FontRound(Device, X, Y, W, NamePlateH, Corner, Shade(Color, BarBorderShade));
        FontRound(Device, X + BarBorder, Y + BarBorder, W - 2 * BarBorder, NamePlateH - 2 * BarBorder, Corner - BarBorder, PlateColor);
        FontLine(Device, B.Name, X, Y, W, NamePlateH, Color);
    }
    if (B.bHealth) {
        DWORD Color = PaletteColor(B.Color);
        //The number takes the room of its own digits, so the plate is as wide as the health needs.
        char Text[16];
        sprintf_s(Text, "%d", B.Health);
        float Digits = MonoWidth(Text, Cell), W = BarPad + Digits + BarGap + BarWidth + BarPad;
        float X = static_cast<float>(static_cast<int>(B.X - W / 2)), Y = static_cast<float>(static_cast<int>(B.Y - BarPlateH / 2));
        FontRound(Device, X, Y, W, BarPlateH, Corner, Shade(Color, BarBorderShade));
        FontRound(Device, X + BarBorder, Y + BarBorder, W - 2 * BarBorder, BarPlateH - 2 * BarBorder, Corner - BarBorder, PlateColor);
        Mono(Device, Text, X + BarPad, Y, BarPlateH, Cell, Color);
        float BarX = X + BarPad + Digits + BarGap, BarW = BarWidth;
        float BarY = static_cast<float>(static_cast<int>(Y + (BarPlateH - BarHeight) / 2));
        float Share = B.Most > 0 ? static_cast<float>(B.Health) / B.Most : 0;
        Share = Share < 0 ? 0 : Share > 1 ? 1 : Share;
        float Filled = static_cast<float>(static_cast<int>(BarW * Share + 0.5f));
        if (B.Health > 0 && Filled < 1) Filled = 1;
        FontFill(Device, BarX, BarY, BarW, BarHeight, Shade(Color, BarBackShade));
        if (Filled > 0) FontFill(Device, BarX, BarY, Filled, BarHeight, Color);
    }
}

//The labels of the worm whose turn it is go on top of everyone else's.
void DrawBars(IDirect3DDevice9* Device) {
    float Cell = CellWidth(BarPlateH);
    for (int I = 0; I < BarCount; ++I)
        if (!Bars[I].bTurn) DrawBar(Device, Bars[I], Cell);
    for (int I = 0; I < BarCount; ++I)
        if (Bars[I].bTurn) DrawBar(Device, Bars[I], Cell);
}

void DrawFuel(IDirect3DDevice9* Device) {
    if (!Fuel.bShown) return;
    const PALETTEENTRY& P = reinterpret_cast<const PALETTEENTRY*>(PaletteAddress + Delta)[Fuel.Color];
    DWORD Color = 0xFF000000 | (P.peRed << 16) | (P.peGreen << 8) | P.peBlue;
    char Text[16];
    sprintf_s(Text, "%d", Fuel.Fuel);
    float Cell = CellWidth(FuelPlateH);
    //Room for two digits at least, so the plate does not change size as the count passes 10.
    float Digits = MonoWidth(Text, Cell) > 2 * Cell ? MonoWidth(Text, Cell) : 2 * Cell;
    float W = FuelPad + 2 * FuelRingRadius + FuelGap + Digits + FuelPad;
    float X = static_cast<float>(static_cast<int>(Fuel.X - W / 2)), Y = static_cast<float>(static_cast<int>(Fuel.Y - FuelPlateH / 2));
    FontRound(Device, X, Y, W, FuelPlateH, Corner, Shade(Color, BarBorderShade));
    FontRound(Device, X + BarBorder, Y + BarBorder, W - 2 * BarBorder, FuelPlateH - 2 * BarBorder, Corner - BarBorder, PlateColor);
    float CX = X + FuelPad + FuelRingRadius, CY = Y + FuelPlateH / 2;
    Ring(Device, CX, CY, FuelRingRadius, FuelRingThickness, 1, RingBackColor);
    Ring(Device, CX, CY, FuelRingRadius, FuelRingThickness, FuelTop > 0 ? static_cast<float>(Fuel.Fuel) / FuelTop : 0, Color);
    Mono(Device, Text, X + FuelPad + 2 * FuelRingRadius + FuelGap + Digits - MonoWidth(Text, Cell), Y, FuelPlateH, Cell, Color);
}

void DrawClock(IDirect3DDevice9* Device, int WindowW) {
    int Seconds = Clocks.Frames / FramesPerSecond;
    if (Seconds < 0) return;
    char Text[16];
    sprintf_s(Text, "%02d:%02d", Seconds / 60 % 100, Seconds % 60);
    float Cell = CellWidth(ClockHeight), W = MonoWidth(Text, Cell) + 2 * ClockPad, X = WindowW - Margin - W;
    FontRound(Device, X, Margin, W, ClockHeight, Corner, PlateColor);
    Mono(Device, Text, X + ClockPad, Margin, ClockHeight, Cell, TextColor);
}

void DrawTimer(IDirect3DDevice9* Device, int WindowW) {
    int Retreat = Clocks.RetreatMs, Turn = Clocks.TurnMs;
    bool bRetreat = Retreat > 0;
    int Ms = bRetreat ? Retreat : Turn;
    if (Ms < 0 || Ms > 3600000) return;
    //A clock that jumps up, or changes kind, has started again: the ring is full at that value.
    if (bRetreat != bWasRetreat || Ms > ClockLast + 500 || ClockTop < Ms) ClockTop = Ms;
    bWasRetreat = bRetreat;
    ClockLast = Ms;
    int Seconds = (Ms + 999) / 1000;
    char Text[16];
    sprintf_s(Text, "%02d", Seconds);
    float Cell = CellWidth(TimerHeight) - TimerTighten;
    float W = TimerPad + 2 * RingRadius + TimerGap + MonoWidth(Text, Cell) + TimerPad;
    float X = static_cast<float>(static_cast<int>((WindowW - W) / 2));
    DWORD Color = bRetreat ? RetreatColor : Seconds <= LowSeconds ? LowColor : TextColor;
    FontRound(Device, X, Margin, W, TimerHeight, TimerCorner, PlateColor);
    float CX = X + TimerPad + RingRadius, CY = Margin + TimerHeight / 2;
    Ring(Device, CX, CY, RingRadius, RingThickness, 1, RingBackColor);
    Ring(Device, CX, CY, RingRadius, RingThickness, ClockTop > 0 ? static_cast<float>(Ms) / ClockTop : 0, Color);
    float TextX = X + TimerPad + 2 * RingRadius + TimerGap;
    //A number under 10 gets a faded 0 in front of it.
    if (Seconds < 10) {
        Mono(Device, "0", TextX, Margin, TimerHeight, Cell, (Color & 0x00FFFFFF) | (FadedAlpha << 24));
        Mono(Device, Text + 1, TextX + Cell, Margin, TimerHeight, Cell, Color);
    } else {
        Mono(Device, Text, TextX, Margin, TimerHeight, Cell, Color);
    }
}
}

void TurnInstall() {
    //"hud": { "turn_ui": 1 } in User\settings.json keeps WA's timers and health labels.
    bOff = WkSetting("hud", "turn_ui", 0) == 1;
    TimersSite = wkHud_Find("timers", 0);
    Logf(bOff ? "turn UI switched off in settings.json" : "turn UI ready (needs the fixed-size layer and wkHud.font)");
}

bool TurnOn() {
    return !bOff && FontActive();
}

bool TurnVisible() {
    return TurnOn() && Runtime() != nullptr;
}

void TurnBeginFrame() {
    BarCount = 0;
    //A frame without the label ends the flight: the next one's ring starts full again.
    if (!Fuel.bShown) FuelTop = 0;
    Fuel.bShown = false;
    BYTE* Game = TurnOn() ? Runtime() : nullptr;
    BYTE* World = Game ? Field<BYTE*>(Game, RuntimeWorldOffset) : nullptr;
    BYTE* Root = Game ? Field<BYTE*>(Game, RuntimeRootOffset) : nullptr;
    Clocks.bRead = World && Root;
    if (!Clocks.bRead) return;
    Clocks.Tick = GetTickCount();
    Clocks.Frames = Field<int>(World, WorldFrameOffset);
    Clocks.TurnMs = Field<int>(Root, RootTurnMsOffset);
    Clocks.RetreatMs = Field<int>(Root, RootRetreatMsOffset);
}

bool TurnName(BYTE* Entity, float X, float Y, const char* Text, BYTE Color) {
    if (!TurnOn() || !Entity || strlen(Text) >= sizeof(Bars[0].Name)) return false;
    //A worm without a name gets no plate, and WA's empty box is not drawn either.
    if (!Text[0]) return true;
    FBar* B = BarOf(Entity);
    if (!B) return false;
    B->bName = true;
    B->NameX = X;
    B->NameY = Y;
    B->NameColor = Color;
    strcpy_s(B->Name, Text);
    return true;
}

bool TurnFuel(float X, float Y, const char* Text, BYTE Color) {
    if (!TurnOn() || !Text[0]) return false;
    for (const char* C = Text; *C; ++C)
        if (*C < '0' || *C > '9') return false;
    int Left = atoi(Text);
    if (Left > FuelTop) FuelTop = Left;
    Fuel = {X, Y, Left, Color, true};
    return true;
}

bool TurnHealth(BYTE* Entity, float X, float Y, const char* Text, BYTE Color) {
    if (!TurnOn() || !Entity) return false;
    //Anything but a plain number (WA also shows other things in this label) stays WA's.
    if (!Text[0]) return false;
    for (const char* C = Text; *C; ++C)
        if (*C < '0' || *C > '9') return false;
    int Health = atoi(Text);
    int& Most = MostOf(Entity);
    if (Health > Most) Most = Health;
    FBar* B = BarOf(Entity);
    if (!B) return false;
    B->bHealth = true;
    B->X = X;
    B->Y = Y;
    B->Health = Health;
    B->Most = Most;
    B->Color = Color;
    return true;
}

void TurnDraw(IDirect3DDevice9* Device, int WindowW, int WindowH) {
    if (!Clocks.bRead || GetTickCount() - Clocks.Tick > ClocksLastMs || !FontBegin(Device)) return;
    //WA's own timers go once ours are really on screen.
    if (!bTimersHidden && TimersSite >= 0) {
        wkHud_SetHidden(TimersSite, 1);
        bTimersHidden = true;
        Logf("turn UI: drawing; WA's timers at the bottom left are hidden");
    }
    RECT Whole = {0, 0, WindowW, WindowH};
    Device->SetScissorRect(&Whole);
    DrawBars(Device);
    DrawFuel(Device);
    DrawClock(Device, WindowW);
    DrawTimer(Device, WindowW);
}
