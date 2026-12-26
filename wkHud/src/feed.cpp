//The announcement feed: WA's lines at the top middle of the screen, shown as a list at the top left.
//A new line slides in from the left at the top and pushes the older ones down.
//A line whose time is up slides out to the left and leaves the list once it is off screen.
//The fixed-size layer hands over the lines (see fixed.cpp), so the feed needs that layer and our font.
#include "internal.h"
#include "../../common/settings.h"
#include <d3d9.h>
#include <cmath>
#include <cstring>

namespace {
const DWORD PaletteAddress = 0x8AC8C8; //256 PALETTEENTRY of the frame, WA.exe 3.8.1 as linked at 0x400000.

//Layout, in window pixels.
const float Left = 8, Top = 8;
const float EntryHeight = 21, EntryGap = 3;
const float SidePad = 7; //Room between the box's side and its text.
const float Border = 1;
const float Corner = 4; //Radius of the box's corners.
//Timing, in milliseconds.
const double LifeMs = 5000; //How long a line stays before it leaves.
const double SlideMs = 280; //Length of the slide in and of the slide out.
const double SameWithinMs = 500; //The same text seen again within this is the same announcement.
const float SettleRate = 14; //How fast a line closes in on its row, per second.
const DWORD FillColor = 0xFF000000;
const float BorderShade = 0.55f; //The frame is the text's colour at this brightness.

const int MaxEntries = 8;
const int TextBytes = 0x100;

struct FEntry {
    char Text[TextBytes];
    BYTE Color; //Palette index of the text.
    int Source;
    double Born, Expires, Seen;
    float Y;
};
FEntry Entries[MaxEntries]; //Newest first.
int EntryCount = 0;

//WA's sites that feed the list: a commentary line is new each time its text changes, the turn start line counts down in place.
struct FSource { const char* Site; bool bInPlace; int Index; };
FSource Sources[] = {{"comment.draw", false, -1}, {"turn_start.draw", true, -1}};
const int SourceCount = sizeof(Sources) / sizeof(Sources[0]);

bool bOff = false;
double LastDraw = 0;

double NowMs() {
    static LARGE_INTEGER Frequency = {};
    if (!Frequency.QuadPart) QueryPerformanceFrequency(&Frequency);
    LARGE_INTEGER Count;
    QueryPerformanceCounter(&Count);
    return static_cast<double>(Count.QuadPart) * 1000.0 / static_cast<double>(Frequency.QuadPart);
}

void Remove(int At) {
    for (int I = At; I + 1 < EntryCount; ++I) Entries[I] = Entries[I + 1];
    --EntryCount;
}

void Insert(int Source, const char* Text, BYTE Color, double Now) {
    //A full list lets its oldest line go at once.
    if (EntryCount == MaxEntries) --EntryCount;
    for (int I = EntryCount; I > 0; --I) Entries[I] = Entries[I - 1];
    FEntry& E = Entries[0];
    strcpy_s(E.Text, Text);
    E.Color = Color;
    E.Source = Source;
    E.Born = E.Seen = Now;
    E.Expires = Now + LifeMs;
    E.Y = Top;
    ++EntryCount;
}

float EaseOut(float T) {
    float U = 1 - T;
    return 1 - U * U * U;
}

DWORD Shade(DWORD Color, float Share) {
    DWORD R = static_cast<DWORD>(((Color >> 16) & 0xFF) * Share), G = static_cast<DWORD>(((Color >> 8) & 0xFF) * Share), B = static_cast<DWORD>((Color & 0xFF) * Share);
    return 0xFF000000 | (R << 16) | (G << 8) | B;
}
}

void FeedInstall() {
    //"hud": { "feed": 1 } in User\settings.json leaves WA's lines at the top middle.
    bOff = WkSetting("hud", "feed", 0) == 1;
    for (FSource& S : Sources) S.Index = wkHud_Find(S.Site, 0);
    Logf(bOff ? "announcement feed switched off in settings.json" : "announcement feed ready (needs the fixed-size layer and wkHud.font)");
}

int FeedSource(int Site) {
    if (bOff || !FontActive()) return 0;
    for (int I = 0; I < SourceCount; ++I)
        if (Sources[I].Index == Site) return I + 1;
    return 0;
}

void FeedNote(int Source, const char* Text, BYTE Color) {
    if (Source < 1 || Source > SourceCount || !Text[0]) return;
    double Now = NowMs();
    //The line WA is still showing is the newest one this source gave.
    for (int I = 0; I < EntryCount; ++I) {
        FEntry& E = Entries[I];
        if (E.Source != Source) continue;
        bool bStillShown = Now - E.Seen < SameWithinMs;
        if (bStillShown && strcmp(E.Text, Text) == 0) {
            E.Seen = Now;
            return;
        }
        if (bStillShown && Sources[Source - 1].bInPlace && Now < E.Expires) {
            strcpy_s(E.Text, Text);
            E.Color = Color;
            E.Seen = Now;
            E.Expires = Now + LifeMs;
            return;
        }
        break;
    }
    Insert(Source, Text, Color, Now);
}

bool FeedVisible() {
    return EntryCount > 0;
}

void FeedDraw(IDirect3DDevice9* Device, int WindowW, int WindowH) {
    if (EntryCount == 0) return;
    double Now = NowMs();
    float Dt = static_cast<float>(Now - LastDraw) / 1000.0f;
    if (Dt < 0 || Dt > 0.1f) Dt = 0.1f;
    LastDraw = Now;
    for (int I = EntryCount - 1; I >= 0; --I)
        if (Now >= Entries[I].Expires + SlideMs) Remove(I);
    if (EntryCount == 0 || !FontBegin(Device)) return;
    RECT Whole = {0, 0, WindowW, WindowH};
    Device->SetScissorRect(&Whole);
    const PALETTEENTRY* Palette = reinterpret_cast<const PALETTEENTRY*>(PaletteAddress + Delta);
    float Settle = 1 - expf(-SettleRate * Dt);
    for (int I = 0; I < EntryCount; ++I) {
        FEntry& E = Entries[I];
        float Row = Top + I * (EntryHeight + EntryGap);
        E.Y += (Row - E.Y) * Settle;
        float W = FontWidth(E.Text, EntryHeight) + 2 * SidePad;
        //Off screen is the box wholly left of the window.
        float In = static_cast<float>((Now - E.Born) / SlideMs), Out = static_cast<float>((Now - E.Expires) / SlideMs);
        float Shown = In < 1 ? EaseOut(In < 0 ? 0 : In) : 1;
        if (Out > 0) Shown = 1 - (Out > 1 ? 1 : Out) * (Out > 1 ? 1 : Out);
        float X = static_cast<float>(static_cast<int>(Left - (W + Left) * (1 - Shown)));
        float Y = static_cast<float>(static_cast<int>(E.Y + 0.5f));
        const PALETTEENTRY& P = Palette[E.Color];
        DWORD Color = 0xFF000000 | (P.peRed << 16) | (P.peGreen << 8) | P.peBlue;
        FontRound(Device, X, Y, W, EntryHeight, Corner, Shade(Color, BorderShade));
        FontRound(Device, X + Border, Y + Border, W - 2 * Border, EntryHeight - 2 * Border, Corner - Border, FillColor);
        FontLine(Device, E.Text, X, Y, W, EntryHeight, Color);
    }
}
