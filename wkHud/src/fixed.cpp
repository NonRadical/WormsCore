//Keeps the HUD its normal size while wkZoom zooms the match view.
//Under wkZoom WA draws the frame at a "logical" size that is stretched to the window, which would stretch the HUD too.
//So the HUD's draw commands are taken out of WA's queue, drawn on their own at window size into a spare copy, and laid over the stretched frame just before it is shown.
//Needs wkZoom.dll and WA's Direct3D 9 shader renderer; without them the HUD scales as before.
#include "internal.h"
#include "../../common/settings.h"
#include <d3d9.h>
#include <emmintrin.h>
#include <cstdlib>
#include <cstring>
#include "../../wkZoom/src/wkZoom.h"

//0: on, 1: off, 2: also at normal zoom.
//Exported so a test tool can flip it in a running game.
extern "C" __declspec(dllexport) int wkHud_fixed_mode = 0;

namespace {
int& Mode = wkHud_fixed_mode;
//WA.exe 3.8.1, as linked at 0x400000.
const DWORD SessionAddress = 0x7A0884; //GameSession*, null outside a match.
const DWORD DrawQueueAddress = 0x542350; //Draws a command queue: eax = queue, args = display, view.
const DWORD PaletteAddress = 0x8AC8C8; //256 PALETTEENTRY of the frame.
const DWORD ShaderPresentSlotAddress = 0x676828; //Vtable slot of the shader renderer's "upload and draw the frame".
const DWORD ShaderPresentAddress = 0x59CDE0;
const DWORD SessionRuntimeOffset = 0xA0, RuntimeWorldOffset = 0x488, WorldQueueOffset = 0x524;
const DWORD EntityWorldOffset = 0x2C, EntityXOffset = 0x84, EntityYOffset = 0x88;
const DWORD DisplayWOffset = 0x3548, DisplayHOffset = 0x354C, DisplayClipROffset = 0x3558, DisplayClipBOffset = 0x355C;
const DWORD DisplayCXOffset = 0x3560, DisplayCYOffset = 0x3564;
const DWORD RendererWidthOffset = 0x1C, RendererHeightOffset = 0x20, RendererFrameTextureOffset = 0x7C, RendererShaderOffset = 0x84;
const DWORD QueueTopOffset = 0x0, QueueCountOffset = 0x10004, QueueItemsOffset = 0x10008;
const int QueueMax = 0x800, QueueBytes = 0x10008 + QueueMax * 4;
//Command layouts: type, layer, then per type.
const int CmdScreenBitmap = 1, CmdWorldBitmap = 2, CmdScreenSprite = 4;
const int CmdScreenBitmapBytes = 0x28, CmdScreenSpriteBytes = 0x18;


const BYTE KeyIndex = 0xFD; //Palette index standing for "nothing drawn here" in the HUD copy.
const long LabelClearance = 20; //Pixels a label moves away from its entity per unit of zoom.
const long NameRest = 42, HealthRest = 25; //Pixels a worm's name and health sit above it when it is not its turn.
const long TurnLift = 12; //Pixels more the labels of the worm with the turn are lifted.
int NameSite = -1, HealthSite = -1, FuelSite = -1;

struct FTag { BYTE Fix; short Site; long EntityX, EntityY; BYTE* Entity; };
FTag Tags[QueueMax] = {};
bool bTagsUsed = false;
int CallStart[512] = {};

FWkZoomFrame Frame = {};
void (__cdecl* GetFrame)(FWkZoomFrame*) = nullptr;
void (__cdecl* SetOverlay)(FWkZoomOverlay, void*) = nullptr;
bool bOverlaySet = false;

BYTE* OwnQueue = nullptr;
BYTE* HudPixels = nullptr; //The HUD at window size, one palette index per pixel.
int HudW = 0, HudH = 0, HudCapacity = 0;
bool bHudValid = false;
//Per row of the HUD copy: whether it holds anything, and whether the texture's copy of it is out of date.
const int MaxRows = 8192;
bool RowUsed[MaxRows], RowDirty[MaxRows];
int RowsW = 0, RowsH = 0;

//True when every pixel of the row is the see-through index.
bool AllKey(const BYTE* Row, int W) {
    const __m128i Key = _mm_set1_epi8(static_cast<char>(KeyIndex));
    int X = 0;
    for (; X + 16 <= W; X += 16)
        if (_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(Row + X)), Key)) != 0xFFFF) return false;
    for (; X < W; ++X)
        if (Row[X] != KeyIndex) return false;
    return true;
}

IDirect3DTexture9* HudTexture = nullptr;
IDirect3DTexture9* PaletteTexture = nullptr;
IDirect3DStateBlock9* SavedState = nullptr;
int TextureW = 0, TextureH = 0;
bool bReported = false, bFailed = false;

template <class T> T& Field(void* Base, DWORD Offset) {
    return *reinterpret_cast<T*>(static_cast<BYTE*>(Base) + Offset);
}

template <class T> void SafeRelease(T*& P) {
    if (P) { P->Release(); P = nullptr; }
}

BYTE* WorldQueue() {
    BYTE* Session = *reinterpret_cast<BYTE**>(SessionAddress + Delta);
    BYTE* Runtime = Session ? Field<BYTE*>(Session, SessionRuntimeOffset) : nullptr;
    BYTE* World = Runtime ? Field<BYTE*>(Runtime, RuntimeWorldOffset) : nullptr;
    return World ? Field<BYTE*>(World, WorldQueueOffset) : nullptr;
}

//The functions of wkZoom are looked up when first needed, because it loads after us.
bool ZoomReady() {
    if (GetFrame) return true;
    HMODULE Zoom = GetModuleHandleA("wkZoom.dll");
    if (!Zoom) return false;
    auto Get = reinterpret_cast<void (__cdecl*)(FWkZoomFrame*)>(GetProcAddress(Zoom, "wkZoom_GetFrame"));
    SetOverlay = reinterpret_cast<void (__cdecl*)(FWkZoomOverlay, void*)>(GetProcAddress(Zoom, "wkZoom_SetOverlay"));
    if (!Get || !SetOverlay) return false;
    GetFrame = Get;
    return true;
}

void SetDisplaySize(BYTE* Display, int W, int H) {
    Field<int>(Display, DisplayWOffset) = W;
    Field<int>(Display, DisplayHOffset) = H;
    Field<int>(Display, DisplayClipROffset) = W;
    Field<int>(Display, DisplayClipBOffset) = H;
    Field<int>(Display, DisplayCXOffset) = W / 2;
    Field<int>(Display, DisplayCYOffset) = H / 2;
}

DWORD* AddCommand(int Bytes) {
    long Top = Field<long>(OwnQueue, QueueTopOffset) - Bytes;
    int Count = Field<int>(OwnQueue, QueueCountOffset);
    if (Top < 0 || Count >= QueueMax) return nullptr;
    Field<long>(OwnQueue, QueueTopOffset) = Top;
    DWORD* Command = reinterpret_cast<DWORD*>(OwnQueue + 4 + Top);
    Field<DWORD*>(OwnQueue, QueueItemsOffset + Count * 4) = Command;
    Field<int>(OwnQueue, QueueCountOffset) = Count + 1;
    return Command;
}

long WholePixels(long long FixedPoint) {
    return static_cast<long>(FixedPoint) & 0xFFFF0000;
}

//Copy one of WA's commands into our queue, placed for a frame of the window's size.
//False leaves it to WA.
bool TakeCommand(const DWORD* Command, const FTag& Tag, const long* View) {
    int Fix = Tag.Fix;
    long ShiftX = static_cast<long>(Frame.LogicalW - Frame.WindowW) / 2 * 0x10000;
    long ShiftY = static_cast<long>(Frame.LogicalH - Frame.WindowH) / 2 * 0x10000;
    if (Command[0] == CmdScreenBitmap || Command[0] == CmdScreenSprite) {
        if (Fix < FixTL || Fix > FixBR) return false;
        //An announcement goes to the feed and WA's own box is not drawn.
        char Text[0x100];
        BYTE Color = 0;
        int Feed = FeedSource(Tag.Site);
        if (Feed && Command[0] == CmdScreenBitmap && FontRead(Command, Text, &Color)) {
            FeedNote(Feed, Text, Color);
            return true;
        }
        int Bytes = Command[0] == CmdScreenBitmap ? CmdScreenBitmapBytes : CmdScreenSpriteBytes;
        DWORD* Out = AddCommand(Bytes);
        if (!Out) return false;
        memcpy(Out, Command, Bytes);
        //Positions count from the middle of the frame, so an edge-held piece moves by half the size change.
        int Column = (Fix - FixTL) % 3, Row = (Fix - FixTL) / 3;
        Out[2] += (Column == 0 ? ShiftX : Column == 2 ? -ShiftX : 0);
        Out[3] += (Row == 0 ? ShiftY : -ShiftY);
        if (Out[0] == CmdScreenBitmap) FontTake(Out, Frame.WindowW, Frame.WindowH);
        return true;
    }
    if (Command[0] == CmdWorldBitmap && (Fix == FixWorld || Fix == FixEntity)) {
        long long X = static_cast<long>(Command[3]), Y = static_cast<long>(Command[4]);
        long long AnchorX = X, AnchorY = Y, OffsetX = 0, OffsetY = 0;
        if (Fix == FixEntity) {
            //The entity's place scales with the view; the label keeps its pixel distance to it.
            AnchorX = Tag.EntityX;
            AnchorY = Tag.EntityY;
            OffsetX = X - AnchorX;
            OffsetY = Y - AnchorY;
            //WA floats the labels of the worm with the turn up the screen; ours only lift a little.
            long long Rest = (Tag.Site == NameSite ? NameRest : Tag.Site == HealthSite ? HealthRest : 0) * 0x10000LL;
            if (Rest && TurnOn() && OffsetY < -Rest - TurnLift * 0x10000LL) OffsetY = -Rest - TurnLift * 0x10000LL;
            long long Spread = static_cast<long long>(LabelClearance) * 0x10000 * (Frame.WindowW - Frame.LogicalW) / Frame.LogicalW;
            OffsetY += OffsetY < 0 ? -Spread : Spread;
        }
        long long ScreenX = (AnchorX - View[0]) * Frame.WindowW / Frame.LogicalW + OffsetX;
        long long ScreenY = (AnchorY - View[1]) * Frame.WindowH / Frame.LogicalH + OffsetY;
        //Bitmap at 4, width at 7, height at 8, flags at 9.
        const DWORD Made[10] = {static_cast<DWORD>(CmdScreenBitmap), Command[1], static_cast<DWORD>(WholePixels(ScreenX)), static_cast<DWORD>(WholePixels(ScreenY)), Command[7], Command[8], Command[9], Command[10], Command[11], Command[12]};
        //A worm's name, health and jet pack fuel go to the turn UI's plates and WA's own boxes are not drawn.
        char Text[0x100];
        BYTE Color = 0;
        if (Tag.Site == NameSite && TurnOn() && FontRead(Made, Text, &Color)
            && TurnName(Tag.Entity, Frame.WindowW / 2 + static_cast<float>(static_cast<long>(Made[2]) >> 16), Frame.WindowH / 2 + static_cast<float>(static_cast<long>(Made[3]) >> 16), Text, Color)) return true;
        if (Tag.Site == FuelSite && TurnOn() && FontRead(Made, Text, &Color)
            && TurnFuel(Frame.WindowW / 2 + static_cast<float>(static_cast<long>(Made[2]) >> 16), Frame.WindowH / 2 + static_cast<float>(static_cast<long>(Made[3]) >> 16), Text, Color)) return true;
        if (Tag.Site == HealthSite && TurnOn() && FontRead(Made, Text, &Color)
            && TurnHealth(Tag.Entity, Frame.WindowW / 2 + static_cast<float>(static_cast<long>(Made[2]) >> 16), Frame.WindowH / 2 + static_cast<float>(static_cast<long>(Made[3]) >> 16), Text, Color)) return true;
        DWORD* Out = AddCommand(CmdScreenBitmapBytes);
        if (!Out) return false;
        memcpy(Out, Made, sizeof(Made));
        FontTake(Out, Frame.WindowW, Frame.WindowH);
        return true;
    }
    return false;
}

void* CapturedRenderer = nullptr;
BYTE* CapturedFrame = nullptr;
}

extern "C" void* WkHudShaderPresent = nullptr;
extern "C" void __cdecl WkHudNotePresent(void* Renderer, BYTE* FramePixels) {
    CapturedRenderer = Renderer;
    CapturedFrame = FramePixels;
}

//Stands in the renderer's vtable: notes the renderer (ecx) and the frame's pixels (first stack argument).
extern "C" __declspec(naked) void WkHudPresentThunk() {
    __asm {
        pushad
        push dword ptr [esp + 36]
        push ecx
        call WkHudNotePresent
        add esp, 8
        popad
        jmp dword ptr [WkHudShaderPresent]
    }
}

//Runs WA's queue drawing on a queue of ours.
extern "C" __declspec(naked) void __cdecl WkHudDrawQueue(void* /*queue*/, void* /*display*/, const long* /*view*/, void* /*function*/) {
    __asm {
        push ebp
        mov ebp, esp
        push dword ptr [ebp + 16]
        push dword ptr [ebp + 12]
        mov eax, [ebp + 8]
        call dword ptr [ebp + 20]
        pop ebp
        ret
    }
}

namespace {
void ForgetTags() {
    if (bTagsUsed) memset(Tags, 0, sizeof(Tags));
    bTagsUsed = false;
}

void ReportOnce(const char* What, HRESULT Hr) {
    if (!bFailed) Logf("fixed-size HUD: %s failed (0x%08lX); the HUD scales with the zoom", What, static_cast<unsigned long>(Hr));
    bFailed = true;
}

void ReleaseDeviceObjects() {
    SafeRelease(HudTexture);
    SafeRelease(PaletteTexture);
    SafeRelease(SavedState);
    FontRelease();
    TextureW = TextureH = 0;
}

//Lay the HUD copy over the stretched frame: palette lookup by WA's own shader, key index left transparent.
void DrawOverlay(IDirect3DDevice9* Device, IDirect3DSurface9* Target) {
    if (!bHudValid || bFailed || !CapturedRenderer) return;
    D3DSURFACE_DESC TargetDesc = {};
    if (FAILED(Target->GetDesc(&TargetDesc)) || static_cast<int>(TargetDesc.Width) != HudW || static_cast<int>(TargetDesc.Height) != HudH) return;
    IDirect3DTexture9* WaFrame = Field<IDirect3DTexture9*>(CapturedRenderer, RendererFrameTextureOffset);
    IDirect3DPixelShader9* Shader = Field<IDirect3DPixelShader9*>(CapturedRenderer, RendererShaderOffset);
    if (!WaFrame || !Shader) return;
    HRESULT Hr = S_OK;
    if (!HudTexture || TextureW != HudW || TextureH != HudH) {
        ReleaseDeviceObjects();
        D3DSURFACE_DESC Desc = {};
        if (FAILED(Hr = WaFrame->GetLevelDesc(0, &Desc))) return ReportOnce("reading WA's frame texture", Hr);
        if (Desc.Format != D3DFMT_L8 && Desc.Format != D3DFMT_A8 && Desc.Format != D3DFMT_P8) return ReportOnce("frame texture format", static_cast<HRESULT>(Desc.Format));
        if (FAILED(Hr = Device->CreateTexture(HudW, HudH, 1, 0, Desc.Format, D3DPOOL_MANAGED, &HudTexture, nullptr))) return ReportOnce("creating the HUD texture", Hr);
        if (FAILED(Hr = Device->CreateTexture(256, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &PaletteTexture, nullptr))) return ReportOnce("creating the palette texture", Hr);
        if (FAILED(Hr = Device->CreateStateBlock(D3DSBT_ALL, &SavedState))) return ReportOnce("creating the state block", Hr);
        TextureW = HudW;
        TextureH = HudH;
        memset(RowDirty, 1, sizeof(RowDirty));
    }
    D3DLOCKED_RECT Lock = {};
    //Only the rows that changed go to the texture, a run of them at a time.
    for (int Y = 0; Y < HudH;) {
        if (!RowDirty[Y]) { ++Y; continue; }
        int End = Y;
        while (End < HudH && RowDirty[End]) RowDirty[End++] = false;
        const RECT Rows = {0, Y, HudW, End};
        if (FAILED(Hr = HudTexture->LockRect(0, &Lock, &Rows, 0))) return ReportOnce("locking the HUD texture", Hr);
        for (int Row = Y; Row < End; ++Row)
            memcpy(static_cast<BYTE*>(Lock.pBits) + (Row - Y) * Lock.Pitch, HudPixels + Row * HudW, HudW);
        HudTexture->UnlockRect(0);
        Y = End;
    }
    if (FAILED(Hr = PaletteTexture->LockRect(0, &Lock, nullptr, 0))) return ReportOnce("locking the palette texture", Hr);
    const PALETTEENTRY* Palette = reinterpret_cast<const PALETTEENTRY*>(PaletteAddress + Delta);
    DWORD* Texels = static_cast<DWORD*>(Lock.pBits);
    for (int I = 0; I < 256; ++I)
        Texels[I] = (I == KeyIndex ? 0 : 0xFF000000) | (Palette[I].peRed << 16) | (Palette[I].peGreen << 8) | Palette[I].peBlue;
    PaletteTexture->UnlockRect(0);

    IDirect3DSurface9* OldTarget = nullptr;
    Device->GetRenderTarget(0, &OldTarget);
    SavedState->Capture();
    struct FVertex { float X, Y, Z, Rhw, U, V; };
    float W = static_cast<float>(HudW), H = static_cast<float>(HudH);
    const FVertex Quad[4] = {
        {-0.5f, -0.5f, 0.0f, 1.0f, 0.0f, 0.0f}, {W - 0.5f, -0.5f, 0.0f, 1.0f, 1.0f, 0.0f},
        {-0.5f, H - 0.5f, 0.0f, 1.0f, 0.0f, 1.0f}, {W - 0.5f, H - 0.5f, 0.0f, 1.0f, 1.0f, 1.0f},
    };
    Device->SetRenderTarget(0, Target);
    D3DVIEWPORT9 Viewport = {0, 0, static_cast<DWORD>(HudW), static_cast<DWORD>(HudH), 0.0f, 1.0f};
    Device->SetViewport(&Viewport);
    if (SUCCEEDED(Hr = Device->BeginScene())) {
        Device->SetVertexShader(nullptr);
        Device->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
        Device->SetPixelShader(Shader);
        Device->SetTexture(0, HudTexture);
        Device->SetTexture(1, PaletteTexture);
        for (DWORD Stage = 0; Stage < 2; ++Stage) {
            Device->SetSamplerState(Stage, D3DSAMP_MINFILTER, D3DTEXF_POINT);
            Device->SetSamplerState(Stage, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
            Device->SetSamplerState(Stage, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
            Device->SetSamplerState(Stage, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
            Device->SetSamplerState(Stage, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        }
        Device->SetRenderState(D3DRS_ZENABLE, FALSE);
        Device->SetRenderState(D3DRS_CLIPPING, FALSE);
        Device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        Device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        Device->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE);
        Device->SetRenderState(D3DRS_ALPHAREF, 0x80);
        Device->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL);
        Device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        Device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        Device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        Hr = Device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, Quad, sizeof(FVertex));
        FontDraw(Device);
        FeedDraw(Device, HudW, HudH);
        TurnDraw(Device, HudW, HudH);
        FontFlush(Device);
        Device->EndScene();
    }
    SavedState->Apply();
    if (OldTarget) {
        Device->SetRenderTarget(0, OldTarget);
        OldTarget->Release();
    }
    if (FAILED(Hr)) return ReportOnce("drawing the HUD", Hr);
    if (!bReported) {
        bReported = true;
        Logf("fixed-size HUD: drawing %dx%d over the zoomed frame", HudW, HudH);
    }
}

void __cdecl Overlay(EWkZoomEvent Event, IDirect3DDevice9* Device, IDirect3DSurface9* Target, void*) {
    if (Event == EWkZoomEvent::Release) ReleaseDeviceObjects();
    else if (Event == EWkZoomEvent::Draw && Device && Target) DrawOverlay(Device, Target);
}

//Remember where the command a site is about to queue will land.
void TagNext(BYTE* Queue, int Fix, int Site, long EntityX = 0, long EntityY = 0, BYTE* Entity = nullptr) {
    if (!Queue) return;
    int Count = Field<int>(Queue, QueueCountOffset);
    if (Count < 0 || Count >= QueueMax) return;
    Tags[Count] = {static_cast<BYTE>(Fix), static_cast<short>(Site), EntityX, EntityY, Entity};
    bTagsUsed = true;
}
}

void FixedTag(int Index, FWkHudRegs* Regs, DWORD* Args) {
    if (Mode == 1) return;
    const FSite& Site = Sites[Index];
    if (Site.Kind == EWkHudKind::Call) {
        BYTE* Queue = WorldQueue();
        CallStart[Index] = Queue ? Field<int>(Queue, QueueCountOffset) : -1;
    } else if (Site.Kind == EWkHudKind::EntityBitmap) {
        BYTE* Entity = reinterpret_cast<BYTE*>(Args[0]);
        BYTE* World = Entity ? Field<BYTE*>(Entity, EntityWorldOffset) : nullptr;
        if (World) TagNext(Field<BYTE*>(World, WorldQueueOffset), Site.Fix, Index, Field<long>(Entity, EntityXOffset), Field<long>(Entity, EntityYOffset), Entity);
    } else if (Site.Kind == EWkHudKind::ScreenBitmap || Site.Kind == EWkHudKind::ScreenSprite || Site.Kind == EWkHudKind::Bitmap) {
        TagNext(reinterpret_cast<BYTE*>(Regs->Ecx), Site.Fix, Index);
    }
}

void FixedLeave(int Index) {
    if (Mode == 1 || CallStart[Index] < 0) return;
    BYTE* Queue = WorldQueue();
    int End = Queue ? Field<int>(Queue, QueueCountOffset) : 0;
    for (int I = CallStart[Index]; I < End && I < QueueMax; ++I)
        if (!Tags[I].Fix) {
            Tags[I] = {static_cast<BYTE>(Sites[Index].Fix), static_cast<short>(Index), 0, 0, nullptr};
            bTagsUsed = true;
        }
    CallStart[Index] = -1;
}

void FixedBeforeWorld(FWkHudRegs* Regs, DWORD* Args) {
    bHudValid = false;
    if (!bTagsUsed) return;
    BYTE* Queue = reinterpret_cast<BYTE*>(Regs->Eax);
    BYTE* Display = reinterpret_cast<BYTE*>(Args[0]);
    const long* View = reinterpret_cast<const long*>(Args[1]);
    bool bReady = Mode != 1 && !bFailed && Queue && Display && View && OwnQueue && ZoomReady() && CapturedRenderer && CapturedFrame;
    if (bReady) {
        GetFrame(&Frame);
        bReady = Frame.bActive && Frame.WindowW > 0 && Frame.WindowH > 0 && Frame.LogicalW > 0 && Frame.LogicalH > 0
            && Frame.LogicalW == Field<int>(Display, DisplayWOffset) && Frame.LogicalH == Field<int>(Display, DisplayHOffset)
            && (Mode == 2 || FontActive() || Frame.LogicalW != Frame.WindowW || Frame.LogicalH != Frame.WindowH);
    }
    int Pitch = bReady ? Field<int>(CapturedRenderer, RendererWidthOffset) : 0;
    if (bReady) bReady = Frame.WindowW <= Pitch && Frame.WindowH <= Field<int>(CapturedRenderer, RendererHeightOffset);
    if (!bReady) {
        ForgetTags();
        return;
    }
    if (!bOverlaySet) {
        SetOverlay(&Overlay, nullptr);
        bOverlaySet = true;
    }
    //Move the tagged commands from WA's queue to ours.
    FontBeginFrame();
    TurnBeginFrame();
    Field<long>(OwnQueue, QueueTopOffset) = 0x10000;
    Field<int>(OwnQueue, QueueCountOffset) = 0;
    DWORD** Items = &Field<DWORD*>(Queue, QueueItemsOffset);
    int Count = Field<int>(Queue, QueueCountOffset), Kept = 0;
    if (Count > QueueMax) Count = QueueMax;
    for (int I = 0; I < Count; ++I) {
        if (Tags[I].Fix && Items[I] && TakeCommand(Items[I], Tags[I], View)) continue;
        Items[Kept++] = Items[I];
    }
    Field<int>(Queue, QueueCountOffset) = Kept;
    ForgetTags();
    if (Field<int>(OwnQueue, QueueCountOffset) == 0 && !FeedVisible() && !TurnVisible()) return;

    int W = Frame.WindowW, H = Frame.WindowH;
    if (W * H > HudCapacity) {
        free(HudPixels);
        HudPixels = static_cast<BYTE*>(malloc(W * H));
        HudCapacity = HudPixels ? W * H : 0;
        if (!HudPixels) return;
    }
    //Draw them alone at window size into the frame's memory, keep a copy, and let WA draw the world over it.
    for (int Y = 0; Y < H; ++Y) memset(CapturedFrame + Y * Pitch, KeyIndex, W);
    SetDisplaySize(Display, W, H);
    WkHudDrawQueue(OwnQueue, Display, View, reinterpret_cast<void*>(DrawQueueAddress + Delta));
    SetDisplaySize(Display, Frame.LogicalW, Frame.LogicalH);
    FontOrder(&Field<DWORD*>(OwnQueue, QueueItemsOffset), Field<int>(OwnQueue, QueueCountOffset), W, H);
    //A row with nothing on it is not copied again, and a row that did not change is not uploaded again.
    if (W > MaxRows || H > MaxRows) return;
    if (W != RowsW || H != RowsH) {
        RowsW = W;
        RowsH = H;
        memset(HudPixels, KeyIndex, W * H);
        memset(RowUsed, 0, sizeof(RowUsed));
        memset(RowDirty, 1, sizeof(RowDirty));
    }
    for (int Y = 0; Y < H; ++Y) {
        const BYTE* Row = CapturedFrame + Y * Pitch;
        bool bUsed = !AllKey(Row, W);
        if (!bUsed && !RowUsed[Y]) continue;
        memcpy(HudPixels + Y * W, Row, W);
        RowUsed[Y] = bUsed;
        RowDirty[Y] = true;
    }
    HudW = W;
    HudH = H;
    bHudValid = true;
}

void FixedInstall() {
    //"hud": { "fixed": n } in User\settings.json: absent or 0 on, 1 off, 2 also at normal zoom (for testing).
    Mode = WkSetting("hud", "fixed", 0);
    for (int& Start : CallStart) Start = -1;
    if (Mode == 1) {
        Logf("fixed-size HUD switched off in settings.json");
        return;
    }
    void** Slot = reinterpret_cast<void**>(ShaderPresentSlotAddress + Delta);
    void* Expected = reinterpret_cast<void*>(ShaderPresentAddress + Delta);
    DWORD Old = 0;
    bool bPatched = false;
    __try {
        if (*Slot == Expected && VirtualProtect(Slot, sizeof(void*), PAGE_READWRITE, &Old)) {
            WkHudShaderPresent = *Slot;
            *Slot = reinterpret_cast<void*>(&WkHudPresentThunk);
            DWORD Ignored = 0;
            VirtualProtect(Slot, sizeof(void*), Old, &Ignored);
            bPatched = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        bPatched = false;
    }
    OwnQueue = static_cast<BYTE*>(VirtualAlloc(nullptr, QueueBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!bPatched || !OwnQueue) {
        Mode = 1;
        Logf("fixed-size HUD unavailable: the shader renderer was not found where WA 3.8.1 has it");
        return;
    }
    Logf("fixed-size HUD ready (needs wkZoom.dll and the Direct3D 9 shader renderer)");
    FontInstall();
    FeedInstall();
    TurnInstall();
    NameSite = wkHud_Find("worm.name", 0);
    HealthSite = wkHud_Find("worm.health", 0);
    FuelSite = wkHud_Find("worm.fuel", 0);
}
