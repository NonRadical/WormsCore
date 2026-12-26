//Shared between the files of wkHud.dll; not part of its public interface.
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "wkHud.h"

//How a site's drawing keeps its size when the view is zoomed (see fixed.cpp).
enum EFix {
    FixNone, //Drawn with the world, so it scales with the zoom.
    FixTL, FixTC, FixTR, //Screen piece held at an edge of the window: top left, top centre, top right.
    FixBL, FixBC, FixBR, //Bottom left, bottom centre, bottom right.
    FixWorld, //Label at a world position: follows that position on screen.
    FixEntity, //Label of an entity (first argument): keeps its distance to the entity.
};

//A call in WA.exe (addresses as linked at 0x400000) and the stack bytes its target removes.
struct FSite { DWORD Address; DWORD Target; WORD StackBytes; EWkHudKind Kind; const char* Name; int Fix; };

extern const FSite Sites[];
extern const int SiteCount;
extern DWORD Delta; //Add to an address linked at 0x400000 to get where it is in this process.

void Logf(const char* Format, ...);

//Own font for HUD text (font.cpp).
//The fixed-size layer feeds and draws it.
struct IDirect3DDevice9;
void FontInstall();
bool FontActive();
//A Text site is about to fill the text box in Args[0].
void FontNoteText(DWORD* Args);
void FontBeginFrame();
//The fixed-size layer draws this screen-bitmap command at window size; if it is a text box, its text becomes ours.
void FontTake(const DWORD* Command, int WindowW, int WindowH);
//After the layer's queue was drawn: Sorted is WA's drawing order (last entry first), used to hide covered text.
void FontOrder(DWORD* const* Sorted, int Count, int WindowW, int WindowH);
//Draw the frame's text on the current render target (inside a scene).
void FontDraw(IDirect3DDevice9* Device);
void FontRelease();
//For other drawers of text: the states (false = no font), a filled box, a string centred in a box, and a string's width in a box of that height.
bool FontBegin(IDirect3DDevice9* Device);
void FontFill(IDirect3DDevice9* Device, float X, float Y, float W, float H, DWORD Color);
//A filled box with rounded corners and soft edges.
void FontRound(IDirect3DDevice9* Device, float X, float Y, float W, float H, float Radius, DWORD Color);
//Fills, lines and shapes are gathered, and this draws them in one call.
void FontFlush(IDirect3DDevice9* Device);
void FontLine(IDirect3DDevice9* Device, const char* Text, float X, float Y, float W, float H, DWORD Color);
float FontWidth(const char* Text, float BoxH);
//The text and glyph colour of the text box a screen-bitmap command draws; false if it is not one.
bool FontRead(const DWORD* Command, char* Text, BYTE* Color);

//The announcement feed (feed.cpp).
void FeedInstall();
//Nonzero when the feed shows what this site draws; the number names the source.
int FeedSource(int Site);
void FeedNote(int Source, const char* Text, BYTE Color);
bool FeedVisible();
void FeedDraw(IDirect3DDevice9* Device, int WindowW, int WindowH);

//Plain coloured triangles (three points each), drawn with the font's states.
struct FShapePoint { float X, Y; DWORD Color; };
void FontShape(IDirect3DDevice9* Device, const FShapePoint* Points, int Triangles);

//The turn UI (turn.cpp): match clock, turn timer and health bars in the overlay.
void TurnInstall();
//True when our turn UI is in use, and when it has something to draw.
bool TurnOn();
bool TurnVisible();
void TurnBeginFrame();
//A worm's health label at a window position (the label's middle); false leaves the label to WA.
bool TurnName(BYTE* Entity, float X, float Y, const char* Text, BYTE Color);
bool TurnFuel(float X, float Y, const char* Text, BYTE Color);
bool TurnHealth(BYTE* Entity, float X, float Y, const char* Text, BYTE Color);
void TurnDraw(IDirect3DDevice9* Device, int WindowW, int WindowH);

void FixedInstall();
//A site with a fix mode other than FixNone is about to run its call (not skipped).
void FixedTag(int Index, FWkHudRegs* Regs, DWORD* Args);
//An EWkHudKind::Call site's function returned.
void FixedLeave(int Index);
//WA is about to draw its queue of world commands; Regs and Args are that call's.
void FixedBeforeWorld(FWkHudRegs* Regs, DWORD* Args);
