//Draws HUD text with our own font instead of WA's.
//WA bakes each piece of text into a small 8-bit bitmap (a "text box": frame, background, glyphs).
//For the boxes the fixed-size layer draws (see fixed.cpp) we take WA's glyphs out of the bitmap and draw the same string over the box from a high-resolution atlas, scaled to fit the box.
//The atlas is the file wkHud.font beside WA.exe, written by gen_font.py; without it WA's font stays.
#include "internal.h"
#include <d3d9.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
//WA.exe 3.8.1, as linked at 0x400000.
const DWORD SessionAddress = 0x7A0884; //GameSession*, null outside a match.
const DWORD PaletteAddress = 0x8AC8C8; //256 PALETTEENTRY of the frame.
//Text box: the object SetTextboxText (0x4FB070) fills.
const DWORD BoxBitmapOffset = 0xC, BoxTextOffset = 0x1C, BoxWOffset = 0x120, BoxHOffset = 0x124, BoxFillOffset = 0x128, BoxBorderOffset = 0x12C;
const int BoxTextBytes = 0x100;
//Bitmap object.
const DWORD BitmapBitsOffset = 0x8, BitmapStrideOffset = 0x10, BitmapWOffset = 0x14, BitmapHOffset = 0x18;

//Layout: how big the capital letters are in a box, and the room kept at its sides.
const float CapOfFramedBox = 0.53f; //Share of a framed box's height (WA: 9 of 17 pixels).
const float CapOfBareText = 0.95f; //Share of the glyph area's height for text without a frame (timer digits).
const float SideRoomFramed = 4.0f, SideRoomBare = 1.0f;
const int FrameThickness = 1; //Frame pixels at each edge of a framed box; one more sits inside each corner.
const float MipBias = -0.5f; //Sharper pick between the atlas's scaled-down copies.

struct FGlyph { WORD X, Y, W, H; float Left, Top, Advance; bool bPresent; };
struct FFont {
    int AtlasW, AtlasH;
    float Em, Ascent, Descent, Cap;
    FGlyph Glyphs[256];
    BYTE* Coverage;
} Font = {};
bool bLoaded = false;

//A text box we have seen WA fill: its bitmap, and what we took out of it.
struct FBox {
    BYTE* Bitmap;
    BYTE* Box;
    BYTE Color; //Palette index of WA's glyphs.
    bool bHasColor;
    bool bFramed;
    short AreaX, AreaY, AreaW, AreaH; //Where the text sits inside the bitmap.
};
const int MaxBoxes = 256;
FBox Boxes[MaxBoxes] = {};
int BoxCount = 0;
void* BoxesSession = nullptr;

//One string to draw this frame, in window pixels.
struct FItem {
    float X, Y, W, H;
    bool bFramed;
    BYTE Color;
    const DWORD* Command; //The draw command of its box.
    RECT Bounds; //The box on screen.
    int Order; //Place of the box in the frame's drawing order, -1 if it was not drawn.
    char Text[BoxTextBytes];
};
const int MaxItems = 128;
FItem Items[MaxItems];
int ItemCount = 0;

//Every bitmap the layer draws, in drawing order: a later one hides the text of an earlier box it covers.
struct FCover { RECT Rect; int Order; };
const int MaxCovers = 0x800;
FCover Covers[MaxCovers];
int CoverCount = 0;
const int CmdScreenBitmap = 1;

struct FVertex { float X, Y, Z, Rhw; DWORD Color; float U, V; };
const int MaxGlyphs = 2048;
FVertex* Vertices = nullptr;
IDirect3DTexture9* Atlas = nullptr;
bool bAtlasFailed = false;
int Batched = 0; //Vertices waiting in Vertices for one draw call.
float WhiteU = 0, WhiteV = 0; //A fully covered atlas texel, which plain shapes sample so they share the text's draw call.

//Find a texel whose neighbours are all covered too, or make one in empty space.
bool FindWhite() {
    for (int Want = 255; Want >= 0; Want -= 255)
        for (int Y = 1; Y + 1 < Font.AtlasH; ++Y)
            for (int X = 1; X + 1 < Font.AtlasW; ++X) {
                bool bAll = true;
                for (int Dy = -1; Dy <= 1 && bAll; ++Dy)
                    for (int Dx = -1; Dx <= 1 && bAll; ++Dx) bAll = Font.Coverage[(Y + Dy) * Font.AtlasW + X + Dx] == Want;
                if (!bAll) continue;
                //An empty block must also be clear of every glyph's box.
                if (Want == 0) {
                    bool bFree = true;
                    for (const FGlyph& G : Font.Glyphs)
                        if (G.bPresent && X + 1 >= G.X && X - 1 < G.X + G.W && Y + 1 >= G.Y && Y - 1 < G.Y + G.H) bFree = false;
                    if (!bFree) continue;
                    for (int Dy = -1; Dy <= 1; ++Dy)
                        for (int Dx = -1; Dx <= 1; ++Dx) Font.Coverage[(Y + Dy) * Font.AtlasW + X + Dx] = 255;
                }
                WhiteU = (X + 0.5f) / Font.AtlasW;
                WhiteV = (Y + 0.5f) / Font.AtlasH;
                return true;
            }
    return false;
}

void Flush(IDirect3DDevice9* Device) {
    if (Batched > 0) Device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, Batched / 3, Vertices, sizeof(FVertex));
    Batched = 0;
}

//Room for Count more vertices in the batch.
FVertex* Room(IDirect3DDevice9* Device, int Count) {
    if (Batched + Count > MaxGlyphs * 6) Flush(Device);
    FVertex* At = Vertices + Batched;
    Batched += Count;
    return At;
}

template <class T> T& Field(void* Base, DWORD Offset) {
    return *reinterpret_cast<T*>(static_cast<BYTE*>(Base) + Offset);
}

bool LoadFont(const char* Path) {
    FILE* File = nullptr;
    if (fopen_s(&File, Path, "rb") != 0 || !File) return false;
    struct FHeader { char Magic[4]; DWORD W, H; float Em, Ascent, Descent, Cap; DWORD Count; } Header = {};
    struct FRecord { DWORD Code; WORD X, Y, W, H; float Left, Top, Advance; } Record = {};
    bool bOk = fread(&Header, sizeof(Header), 1, File) == 1 && memcmp(Header.Magic, "WKF1", 4) == 0
        && Header.W > 0 && Header.W <= 4096 && Header.H > 0 && Header.H <= 4096 && Header.Cap > 0 && Header.Count <= 0x10000;
    for (DWORD I = 0; bOk && I < Header.Count; ++I) {
        bOk = fread(&Record, sizeof(Record), 1, File) == 1 && static_cast<DWORD>(Record.X) + Record.W <= Header.W && static_cast<DWORD>(Record.Y) + Record.H <= Header.H;
        if (bOk && Record.Code < 256) Font.Glyphs[Record.Code] = {Record.X, Record.Y, Record.W, Record.H, Record.Left, Record.Top, Record.Advance, true};
    }
    if (bOk) {
        Font.Coverage = static_cast<BYTE*>(malloc(Header.W * Header.H));
        bOk = Font.Coverage && fread(Font.Coverage, 1, Header.W * Header.H, File) == Header.W * Header.H;
    }
    fclose(File);
    if (!bOk) return false;
    Font.AtlasW = static_cast<int>(Header.W);
    Font.AtlasH = static_cast<int>(Header.H);
    Font.Em = Header.Em;
    Font.Ascent = Header.Ascent;
    Font.Descent = Header.Descent;
    Font.Cap = Header.Cap;
    return FindWhite();
}

//The atlas as a white texture with the coverage as alpha, with its scaled-down copies.
bool CreateAtlas(IDirect3DDevice9* Device) {
    int W = Font.AtlasW, H = Font.AtlasH;
    if (FAILED(Device->CreateTexture(W, H, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &Atlas, nullptr))) return false;
    BYTE* Level = static_cast<BYTE*>(malloc(W * H));
    if (!Level) return false;
    memcpy(Level, Font.Coverage, W * H);
    DWORD Levels = Atlas->GetLevelCount();
    for (DWORD I = 0; I < Levels; ++I) {
        D3DLOCKED_RECT Lock = {};
        if (FAILED(Atlas->LockRect(I, &Lock, nullptr, 0))) break;
        for (int Y = 0; Y < H; ++Y) {
            DWORD* Row = reinterpret_cast<DWORD*>(static_cast<BYTE*>(Lock.pBits) + Y * Lock.Pitch);
            for (int X = 0; X < W; ++X) Row[X] = (static_cast<DWORD>(Level[Y * W + X]) << 24) | 0xFFFFFF;
        }
        Atlas->UnlockRect(I);
        //Halve in place for the next level.
        int NewW = W > 1 ? W / 2 : 1, NewH = H > 1 ? H / 2 : 1;
        for (int Y = 0; Y < NewH; ++Y)
            for (int X = 0; X < NewW; ++X) {
                int X0 = X * W / NewW, Y0 = Y * H / NewH;
                int X1 = X0 + 1 < W ? X0 + 1 : X0, Y1 = Y0 + 1 < H ? Y0 + 1 : Y0;
                Level[Y * NewW + X] = static_cast<BYTE>((Level[Y0 * W + X0] + Level[Y0 * W + X1] + Level[Y1 * W + X0] + Level[Y1 * W + X1] + 2) / 4);
            }
        W = NewW;
        H = NewH;
    }
    free(Level);
    return true;
}

//Where a screen-bitmap command draws: it places the middle of the part, counted from the middle of the frame.
RECT CommandRect(const DWORD* Command, int WindowW, int WindowH) {
    long W = static_cast<long>(Command[7]), H = static_cast<long>(Command[8]);
    long Left = WindowW / 2 + (static_cast<long>(Command[2]) >> 16) - W / 2;
    long Top = WindowH / 2 + (static_cast<long>(Command[3]) >> 16) - H / 2;
    return {Left, Top, Left + W, Top + H};
}

//Cut Hole out of the rectangles in Parts; returns the new count.
int Cut(RECT* Parts, int Count, int Room, const RECT& Hole) {
    int Kept = 0;
    RECT Result[16];
    for (int I = 0; I < Count; ++I) {
        RECT R = Parts[I];
        if (Hole.left >= R.right || Hole.right <= R.left || Hole.top >= R.bottom || Hole.bottom <= R.top) {
            if (Kept < 16) Result[Kept++] = R;
            continue;
        }
        if (Hole.top > R.top && Kept < 16) Result[Kept++] = {R.left, R.top, R.right, Hole.top};
        if (Hole.bottom < R.bottom && Kept < 16) Result[Kept++] = {R.left, Hole.bottom, R.right, R.bottom};
        long Top = Hole.top > R.top ? Hole.top : R.top, Bottom = Hole.bottom < R.bottom ? Hole.bottom : R.bottom;
        if (Hole.left > R.left && Kept < 16) Result[Kept++] = {R.left, Top, Hole.left, Bottom};
        if (Hole.right < R.right && Kept < 16) Result[Kept++] = {Hole.right, Top, R.right, Bottom};
    }
    if (Kept > Room) Kept = Room;
    for (int I = 0; I < Kept; ++I) Parts[I] = Result[I];
    return Kept;
}

FBox* FindBox(const BYTE* Bitmap) {
    for (int I = 0; I < BoxCount; ++I)
        if (Boxes[I].Bitmap == Bitmap) return &Boxes[I];
    return nullptr;
}

void ForgetOldMatch() {
    void* Session = *reinterpret_cast<void**>(SessionAddress + Delta);
    if (Session == BoxesSession) return;
    BoxesSession = Session;
    BoxCount = 0;
}

//Take WA's glyphs out of the bitmap, noting their colour and where they sat.
//False if the box is not what we knew.
bool CleanBox(FBox& B, char* Text) {
    __try {
        if (Field<BYTE*>(B.Box, BoxBitmapOffset) != B.Bitmap) return false;
        BYTE* Bits = Field<BYTE*>(B.Bitmap, BitmapBitsOffset);
        int Stride = Field<int>(B.Bitmap, BitmapStrideOffset);
        int W = Field<int>(B.Box, BoxWOffset), H = Field<int>(B.Box, BoxHOffset);
        if (!Bits || W <= 0 || H <= 0 || W > Field<int>(B.Bitmap, BitmapWOffset) || H > Field<int>(B.Bitmap, BitmapHOffset) || W > 2048 || H > 512) return false;
        memcpy(Text, B.Box + BoxTextOffset, BoxTextBytes);
        Text[BoxTextBytes - 1] = 0;
        B.bFramed = Field<int>(B.Box, BoxBorderOffset) != 0;
        int X0 = 0, Y0 = 0, X1 = W, Y1 = H;
        if (B.bFramed) {
            X0 = Y0 = FrameThickness;
            X1 = W - FrameThickness;
            Y1 = H - FrameThickness;
        } else {
            //Without a frame the glyphs sit in cells of their own background colour on a see-through bitmap.
            X0 = W; Y0 = H; X1 = 0; Y1 = 0;
            for (int Y = 0; Y < H; ++Y)
                for (int X = 0; X < W; ++X)
                    if (Bits[Y * Stride + X]) {
                        if (X < X0) X0 = X;
                        if (X >= X1) X1 = X + 1;
                        if (Y < Y0) Y0 = Y;
                        if (Y >= Y1) Y1 = Y + 1;
                    }
        }
        if (X1 <= X0 || Y1 <= Y0) return false;
        BYTE Background = B.bFramed ? static_cast<BYTE>(Field<int>(B.Box, BoxFillOffset)) : Bits[Y0 * Stride + X0];
        //A framed box keeps its rounded corners: those four pixels are frame, not text (WA's descenders reach the last row).
        BYTE* Corners[4] = {Bits + Y0 * Stride + X0, Bits + Y0 * Stride + X1 - 1, Bits + (Y1 - 1) * Stride + X0, Bits + (Y1 - 1) * Stride + X1 - 1};
        BYTE CornerWas[4] = {*Corners[0], *Corners[1], *Corners[2], *Corners[3]};
        if (B.bFramed)
            for (BYTE* Corner : Corners) *Corner = Background;
        int Counts[256] = {};
        for (int Y = Y0; Y < Y1; ++Y)
            for (int X = X0; X < X1; ++X) {
                BYTE C = Bits[Y * Stride + X];
                if (C && C != Background) ++Counts[C];
            }
        int Best = 0;
        for (int I = 1; I < 256; ++I)
            if (Counts[I] > Counts[Best]) Best = I;
        if (Counts[Best] > 0) {
            //WA drew the text again: its main colour is ours, and its pixels go.
            B.Color = static_cast<BYTE>(Best);
            B.bHasColor = true;
            for (int Y = Y0; Y < Y1; ++Y) memset(Bits + Y * Stride + X0, Background, X1 - X0);
        }
        if (B.bFramed)
            for (int I = 0; I < 4; ++I) *Corners[I] = CornerWas[I];
        B.AreaX = static_cast<short>(B.bFramed ? 0 : X0);
        B.AreaY = static_cast<short>(B.bFramed ? 0 : Y0);
        B.AreaW = static_cast<short>(B.bFramed ? W : X1 - X0);
        B.AreaH = static_cast<short>(B.bFramed ? H : Y1 - Y0);
        return B.bHasColor;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

float TextWidth(const char* Text) {
    float Width = 0;
    for (const BYTE* C = reinterpret_cast<const BYTE*>(Text); *C; ++C)
        Width += Font.Glyphs[Font.Glyphs[*C].bPresent ? *C : '?'].Advance;
    return Width;
}

int AddText(const FItem& Item, FVertex* Out, int Room, DWORD Color) {
    float Cap = Item.bFramed ? Item.H * CapOfFramedBox : Item.H * CapOfBareText;
    float ScaleY = Cap / Font.Cap, ScaleX = ScaleY;
    float Width = TextWidth(Item.Text) * ScaleX;
    float Limit = Item.W - 2 * (Item.bFramed ? SideRoomFramed : SideRoomBare);
    if (Width <= 0 || Limit <= 0) return 0;
    if (Width > Limit) {
        ScaleX *= Limit / Width;
        Width = Limit;
    }
    //Capitals are centred in the box; whole-pixel baseline and start keep the edges sharp.
    float Baseline = static_cast<float>(static_cast<int>(Item.Y + (Item.H + Cap) / 2 + 0.5f));
    float Pen = static_cast<float>(static_cast<int>(Item.X + (Item.W - Width) / 2 + 0.5f));
    int Used = 0;
    for (const BYTE* C = reinterpret_cast<const BYTE*>(Item.Text); *C && Used < Room; ++C) {
        const FGlyph& G = Font.Glyphs[Font.Glyphs[*C].bPresent ? *C : '?'];
        if (G.W && G.H && *C != ' ') {
            float X0 = Pen + G.Left * ScaleX - 0.5f, Y0 = Baseline + G.Top * ScaleY - 0.5f;
            float X1 = X0 + G.W * ScaleX, Y1 = Y0 + G.H * ScaleY;
            float U0 = static_cast<float>(G.X) / Font.AtlasW, V0 = static_cast<float>(G.Y) / Font.AtlasH;
            float U1 = static_cast<float>(G.X + G.W) / Font.AtlasW, V1 = static_cast<float>(G.Y + G.H) / Font.AtlasH;
            FVertex* V = Out + Used * 6;
            V[0] = {X0, Y0, 0, 1, Color, U0, V0};
            V[1] = {X1, Y0, 0, 1, Color, U1, V0};
            V[2] = {X0, Y1, 0, 1, Color, U0, V1};
            V[3] = V[2];
            V[4] = V[1];
            V[5] = {X1, Y1, 0, 1, Color, U1, V1};
            ++Used;
        }
        Pen += G.Advance * ScaleX;
    }
    return Used;
}
}

bool FontActive() {
    return bLoaded;
}

void FontInstall() {
    char Path[MAX_PATH];
    DWORD Length = GetModuleFileNameA(nullptr, Path, MAX_PATH);
    while (Length > 0 && Path[Length - 1] != '\\') --Length;
    if (Length + 12 >= MAX_PATH) return;
    strcpy_s(Path + Length, MAX_PATH - Length, "wkHud.font");
    Vertices = static_cast<FVertex*>(malloc(sizeof(FVertex) * 6 * MaxGlyphs));
    bLoaded = Vertices && LoadFont(Path) && Font.Glyphs['?'].bPresent;
    if (bLoaded) Logf("font: %s loaded (atlas %dx%d); HUD text in the fixed-size layer uses it", Path, Font.AtlasW, Font.AtlasH);
    else Logf("font: no usable %s; WA's own font stays", Path);
}

void FontNoteText(DWORD* Args) {
    if (!bLoaded) return;
    ForgetOldMatch();
    BYTE* Box = reinterpret_cast<BYTE*>(Args[0]);
    BYTE* Bitmap = nullptr;
    __try {
        Bitmap = Box ? Field<BYTE*>(Box, BoxBitmapOffset) : nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Bitmap = nullptr;
    }
    if (!Bitmap) return;
    FBox* Known = FindBox(Bitmap);
    if (Known) {
        if (Known->Box != Box) *Known = {Bitmap, Box};
        return;
    }
    if (BoxCount < MaxBoxes) Boxes[BoxCount++] = {Bitmap, Box};
}

void FontBeginFrame() {
    ItemCount = 0;
}

void FontTake(const DWORD* Command, int WindowW, int WindowH) {
    if (!bLoaded || ItemCount >= MaxItems) return;
    ForgetOldMatch();
    FBox* B = FindBox(reinterpret_cast<const BYTE*>(Command[4]));
    if (!B) return;
    FItem& Item = Items[ItemCount];
    if (!CleanBox(*B, Item.Text)) return;
    Item.Command = Command;
    Item.Bounds = CommandRect(Command, WindowW, WindowH);
    Item.Order = -1;
    Item.X = static_cast<float>(Item.Bounds.left + B->AreaX);
    Item.Y = static_cast<float>(Item.Bounds.top + B->AreaY);
    Item.W = B->AreaW;
    Item.H = B->AreaH;
    Item.bFramed = B->bFramed;
    Item.Color = B->Color;
    ++ItemCount;
}

void FontOrder(DWORD* const* Sorted, int Count, int WindowW, int WindowH) {
    CoverCount = 0;
    if (!bLoaded || ItemCount == 0) return;
    //WA draws its sorted queue from the last entry to the first.
    for (int I = Count - 1; I >= 0 && CoverCount < MaxCovers; --I) {
        const DWORD* Command = Sorted[I];
        if (!Command || Command[0] != CmdScreenBitmap) continue;
        int Order = CoverCount;
        Covers[CoverCount++] = {CommandRect(Command, WindowW, WindowH), Order};
        for (int K = 0; K < ItemCount; ++K)
            if (Items[K].Command == Command) Items[K].Order = Order;
    }
}

bool FontRead(const DWORD* Command, char* Text, BYTE* Color) {
    if (!bLoaded) return false;
    ForgetOldMatch();
    FBox* B = FindBox(reinterpret_cast<const BYTE*>(Command[4]));
    if (!B || !CleanBox(*B, Text)) return false;
    *Color = B->Color;
    return true;
}

float FontWidth(const char* Text, float BoxH) {
    return bLoaded ? TextWidth(Text) * BoxH * CapOfFramedBox / Font.Cap : 0;
}

void FontFill(IDirect3DDevice9* Device, float X, float Y, float W, float H, DWORD Color) {
    FVertex* V = Room(Device, 6);
    V[0] = {X - 0.5f, Y - 0.5f, 0, 1, Color, WhiteU, WhiteV};
    V[1] = {X + W - 0.5f, Y - 0.5f, 0, 1, Color, WhiteU, WhiteV};
    V[2] = {X - 0.5f, Y + H - 0.5f, 0, 1, Color, WhiteU, WhiteV};
    V[3] = V[2];
    V[4] = V[1];
    V[5] = {X + W - 0.5f, Y + H - 0.5f, 0, 1, Color, WhiteU, WhiteV};
}

void FontRound(IDirect3DDevice9* Device, float X, float Y, float W, float H, float Radius, DWORD Color) {
    const int Steps = 5, Count = 4 * (Steps + 1);
    const float Soft = 0.5f;
    if (Radius > W / 2) Radius = W / 2;
    if (Radius > H / 2) Radius = H / 2;
    if (W <= 0 || H <= 0) return;
    if (Radius < 1) return FontFill(Device, X, Y, W, H, Color);
    //The outline, clockwise from the top left corner's arc, as a full strength line and a see-through one a pixel further out.
    float In[Count][2], Out[Count][2];
    const float CornerX[4] = {X + Radius, X + W - Radius, X + W - Radius, X + Radius}, CornerY[4] = {Y + Radius, Y + Radius, Y + H - Radius, Y + H - Radius};
    for (int Corner = 0; Corner < 4; ++Corner)
        for (int I = 0; I <= Steps; ++I) {
            float Angle = 3.14159265f + 1.57079633f * (Corner + static_cast<float>(I) / Steps);
            float C = cosf(Angle), S = sinf(Angle);
            int At = Corner * (Steps + 1) + I;
            In[At][0] = CornerX[Corner] + C * (Radius - Soft);
            In[At][1] = CornerY[Corner] + S * (Radius - Soft);
            Out[At][0] = CornerX[Corner] + C * (Radius + Soft);
            Out[At][1] = CornerY[Corner] + S * (Radius + Soft);
        }
    const DWORD Clear = Color & 0x00FFFFFF;
    const float MidX = X + W / 2, MidY = Y + H / 2;
    FVertex* V = Room(Device, Count * 9);
    for (int I = 0; I < Count; ++I, V += 9) {
        int J = (I + 1) % Count;
        const FVertex A = {In[I][0] - 0.5f, In[I][1] - 0.5f, 0, 1, Color, WhiteU, WhiteV}, B = {In[J][0] - 0.5f, In[J][1] - 0.5f, 0, 1, Color, WhiteU, WhiteV};
        const FVertex OuterA = {Out[I][0] - 0.5f, Out[I][1] - 0.5f, 0, 1, Clear, WhiteU, WhiteV}, OuterB = {Out[J][0] - 0.5f, Out[J][1] - 0.5f, 0, 1, Clear, WhiteU, WhiteV};
        V[0] = {MidX - 0.5f, MidY - 0.5f, 0, 1, Color, WhiteU, WhiteV};
        V[1] = A;
        V[2] = B;
        V[3] = A;
        V[4] = OuterA;
        V[5] = B;
        V[6] = B;
        V[7] = OuterA;
        V[8] = OuterB;
    }
}

void FontFlush(IDirect3DDevice9* Device) {
    Flush(Device);
}

void FontShape(IDirect3DDevice9* Device, const FShapePoint* Points, int Triangles) {
    int Count = Triangles * 3;
    if (Count <= 0 || Count > MaxGlyphs * 6) return;
    FVertex* V = Room(Device, Count);
    for (int I = 0; I < Count; ++I) V[I] = {Points[I].X - 0.5f, Points[I].Y - 0.5f, 0, 1, Points[I].Color, WhiteU, WhiteV};
}

void FontLine(IDirect3DDevice9* Device, const char* Text, float X, float Y, float W, float H, DWORD Color) {
    FItem Item = {};
    Item.X = X;
    Item.Y = Y;
    Item.W = W;
    Item.H = H;
    Item.bFramed = true;
    strcpy_s(Item.Text, Text);
    int Length = static_cast<int>(strlen(Text));
    if (Length == 0 || Length > MaxGlyphs) return;
    FVertex* V = Room(Device, Length * 6);
    //Hand back the room the string did not need (spaces).
    Batched -= (Length - AddText(Item, V, Length, Color)) * 6;
}

bool FontBegin(IDirect3DDevice9* Device) {
    if (!bLoaded || bAtlasFailed) return false;
    if (!Atlas && !CreateAtlas(Device)) {
        bAtlasFailed = true;
        if (Atlas) { Atlas->Release(); Atlas = nullptr; }
        Logf("font: could not create the atlas texture; text is missing from cleaned boxes");
        return false;
    }
    Device->SetPixelShader(nullptr);
    Device->SetVertexShader(nullptr);
    Device->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    Device->SetTexture(0, Atlas);
    Device->SetTexture(1, nullptr);
    Device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    Device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    Device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
    Device->SetSamplerState(0, D3DSAMP_MIPMAPLODBIAS, *reinterpret_cast<const DWORD*>(&MipBias));
    Device->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    Device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    Device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    Device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    Device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    Device->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    Device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    Device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    Device->SetRenderState(D3DRS_LIGHTING, FALSE);
    Device->SetRenderState(D3DRS_FOGENABLE, FALSE);
    Device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    Device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    Device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    Device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    Device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    Device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    Device->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    Device->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
    //With clipping on Direct3D clips every vertex on the CPU, which cost most of a millisecond a frame.
    Device->SetRenderState(D3DRS_CLIPPING, FALSE);
    return true;
}

void FontDraw(IDirect3DDevice9* Device) {
    if (ItemCount == 0 || !FontBegin(Device)) return;
    Flush(Device);
    const PALETTEENTRY* Palette = reinterpret_cast<const PALETTEENTRY*>(PaletteAddress + Delta);
    for (int I = 0; I < ItemCount; ++I) {
        const FItem& Item = Items[I];
        if (Item.Order < 0) continue;
        //Only the part of the box that nothing drawn later covers shows its text.
        RECT Parts[16] = {Item.Bounds};
        int PartCount = 1;
        for (int K = Item.Order + 1; K < CoverCount && PartCount > 0; ++K) PartCount = Cut(Parts, PartCount, 16, Covers[K].Rect);
        if (PartCount == 0) continue;
        const PALETTEENTRY& Ink = Palette[Item.Color];
        int Glyphs = AddText(Item, Vertices, MaxGlyphs, 0xFF000000 | (Ink.peRed << 16) | (Ink.peGreen << 8) | Ink.peBlue);
        if (Glyphs == 0) continue;
        for (int P = 0; P < PartCount; ++P) {
            if (Parts[P].left < 0) Parts[P].left = 0;
            if (Parts[P].top < 0) Parts[P].top = 0;
            if (Parts[P].right <= Parts[P].left || Parts[P].bottom <= Parts[P].top) continue;
            Device->SetScissorRect(&Parts[P]);
            Device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, Glyphs * 2, Vertices, sizeof(FVertex));
        }
    }
}

void FontRelease() {
    if (Atlas) { Atlas->Release(); Atlas = nullptr; }
}
