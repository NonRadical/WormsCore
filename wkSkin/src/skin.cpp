//wkSkin.dll: draws a hat on every worm, following the head positions in wkSkin\head.wktrack (made by gen_track.py).
//It learns what WA draws for each worm from wkHud's sites and paints the hats over the frame through wkZoom's overlay.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <wincodec.h>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>
#include "../../wkHud/src/wkHud.h"
#include "../../wkZoom/src/wkZoom.h"
#include "../../common/settings.h"
#include "teams.h"
#include "voice.h"

namespace {
//Addresses in WA.exe 3.8.1 as linked at 0x400000; the image is relocated at run time.
const DWORD ImageBase = 0x400000;
const DWORD SessionAddress = 0x7A0884; //GameSession*, null outside a match.
const DWORD SessionRuntime = 0xA0, RuntimeWorld = 0x488;
const DWORD WorldCameraX = 0x8CEC, WorldCameraY = 0x8CF0; //16.16 world position shown at the middle of the frame.
const DWORD WormTeam = 0xFC, WormIndex = 0x100;
//The match setup: a record per team with its name; teams and worms are numbered from 1.
const DWORD GameInfo = 0x87D438, InfoTeams = 0x450, InfoTeamSize = 0xBB8, InfoTeamName = 0x6, TeamNameSize = 17;
const DWORD MaxTeams = 6, MaxWorms = 8;
//A stretch without any worm drawn after which the next one counts as a new match, in milliseconds.
const DWORD MatchGap = 3000;
const DWORD SpriteMirror = 0x40000, SpriteReverse = 0x800000;


//A hat picture is square with the head's middle at its middle; the head is this share of its width.
const float HeadShare = 0.4f;
//Hats drawn before the frame's worms were seen again stay this long, in milliseconds.
const DWORD StaleAfter = 250;
//Under the HUD's overlay (order 100).
const int OverlayOrder = 10;

const BYTE FlagClipped = 32, FlagNoHead = 64;
//How WA plays a sheet, from the sheet's header.
const WORD PlayLoops = 1, PlayThereAndBack = 2;
//The frozen worm's put-away sprites, which WA plays over 8/9 of the phase when reversed.
const DWORD FirstShortReverse = 469, LastShortReverse = 471;

#pragma pack(push, 1)
struct FTrackFrame { BYTE Flags, Radius; short X, Y, Tilt; BYTE Eye[4]; short ClipAngle, ClipDistance; };
#pragma pack(pop)

struct FSheet { int W, H, Count; WORD Play; const FTrackFrame* Frames; int Held; };

//The pixels of what the worm holds in each frame of one sheet (held.wkover), drawn again over the hat.
struct FHeldSheet {
    int W, H, Count;
    const BYTE* Palette;
    //Per frame: left, top, right, bottom, then the box's colour numbers.
    std::vector<const BYTE*> Frames;
    IDirect3DTexture9* Texture;
    bool bTried;
};
//Frames sit side by side in a held sheet's texture, this many to a row.
const int HeldColumns = 8;

//What WA drew for one worm this frame.
//Team and index are read when the worm is drawn: by the time the overlay draws, a match that ended has freed its worms.
struct FWormDraw { BYTE* Worm; DWORD Team, Index; DWORD Sprite, Phase; long X, Y, CameraX, CameraY; };

struct FHat { std::wstring Path; IDirect3DTexture9* Texture; bool bTried; };

struct FVertex { float X, Y, Z, Rhw, U, V; };

char LogPath[MAX_PATH] = "wkSkin.log";
wchar_t DataDir[MAX_PATH] = L"wkSkin";
wchar_t GameDir[MAX_PATH] = L".";
DWORD Delta = 0;
std::vector<BYTE> TrackData;
std::vector<FSheet> Sheets;
std::vector<BYTE> HeldData;
std::vector<FHeldSheet> HeldSheets;
//Sheet index + 1 for each WA sprite id.
WORD SheetOfSprite[0x10000] = {};
std::vector<FHat> Hats;
BYTE* CurrentWorm = nullptr;
std::vector<FWormDraw> Pending, Shown;
DWORD ShownAt = 0;
IDirect3DStateBlock9* SavedState = nullptr;
//Hats are drawn here first, one texel a world pixel, then enlarged unfiltered so their pixels match the worms'.
IDirect3DTexture9* PixelLayer = nullptr;
int PixelLayerW = 0, PixelLayerH = 0;
bool bSmooth = false;
void (__cdecl* GetFrame)(FWkZoomFrame*) = nullptr;
bool bReported = false;
int LogLeft = 0;

void Logf(const char* Format, ...) {
    FILE* F = nullptr;
    if (fopen_s(&F, LogPath, "a") != 0 || !F) return;
    va_list Args;
    va_start(Args, Format);
    vfprintf(F, Format, Args);
    va_end(Args);
    fputc('\n', F);
    fclose(F);
}

template <typename T> T& Field(void* Base, DWORD Offset) { return *reinterpret_cast<T*>(static_cast<BYTE*>(Base) + Offset); }

bool ReadData(const wchar_t* Name, std::vector<BYTE>& Data) {
    std::wstring Path = std::wstring(DataDir) + L"\\" + Name;
    HANDLE File = CreateFileW(Path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (File == INVALID_HANDLE_VALUE) return false;
    DWORD Size = GetFileSize(File, nullptr), Got = 0;
    Data.resize(Size);
    bool bRead = ::ReadFile(File, Data.data(), Size, &Got, nullptr) && Got == Size;
    CloseHandle(File);
    return bRead;
}

//Optional: without the file nothing is drawn over the hats.
void LoadHeld() {
    if (!ReadData(L"held.wkover", HeldData) || HeldData.size() < 8 || memcmp(HeldData.data(), "WKO1", 4) != 0) return;
    size_t Size = HeldData.size(), At = 8;
    DWORD SheetCount = *reinterpret_cast<DWORD*>(&HeldData[4]);
    for (DWORD I = 0; I < SheetCount; ++I) {
        if (At + 24 + 768 > Size) break;
        const char* Name = reinterpret_cast<const char*>(&HeldData[At]);
        const WORD* Head = reinterpret_cast<const WORD*>(&HeldData[At + 16]);
        FHeldSheet Held = {Head[0], Head[1], Head[2], &HeldData[At + 24], {}, nullptr, false};
        At += 24 + 768;
        for (int F = 0; F < Held.Count; ++F) {
            if (At + 4 > Size) return;
            const BYTE* Box = &HeldData[At];
            if (Box[2] < Box[0] || Box[3] < Box[1] || Box[2] > Held.W || Box[3] > Held.H) return;
            At += 4 + (Box[2] - Box[0]) * (Box[3] - Box[1]);
            if (At > Size) return;
            Held.Frames.push_back(Box);
        }
        for (FSheet& Sheet : Sheets) {
            const char* SheetName = reinterpret_cast<const char*>(Sheet.Frames) - 24;
            if (strncmp(SheetName, Name, 16) == 0 && Sheet.Count == Held.Count && Sheet.W == Held.W && Sheet.H == Held.H) Sheet.Held = static_cast<int>(HeldSheets.size()) + 1;
        }
        HeldSheets.push_back(Held);
    }
}

bool LoadTrack() {
    if (!ReadData(L"head.wktrack", TrackData)) return false;
    DWORD Size = static_cast<DWORD>(TrackData.size());
    if (Size < 8 || memcmp(TrackData.data(), "WKT3", 4) != 0) return false;
    DWORD At = 8, SheetCount = *reinterpret_cast<DWORD*>(&TrackData[4]);
    for (DWORD I = 0; I < SheetCount; ++I) {
        if (At + 24 > Size) return false;
        const WORD* Head = reinterpret_cast<const WORD*>(&TrackData[At + 16]);
        FSheet Sheet = {Head[0], Head[1], Head[2], Head[3], reinterpret_cast<const FTrackFrame*>(&TrackData[At + 24]), 0};
        At += 24 + Sheet.Count * sizeof(FTrackFrame);
        if (At > Size) return false;
        Sheets.push_back(Sheet);
    }
    if (At + 4 > Size) return false;
    DWORD Pairs = *reinterpret_cast<DWORD*>(&TrackData[At]);
    if (At + 4 + Pairs * 4 > Size) return false;
    const WORD* Pair = reinterpret_cast<const WORD*>(&TrackData[At + 4]);
    for (DWORD I = 0; I < Pairs; ++I)
        if (Pair[I * 2 + 1] < Sheets.size()) SheetOfSprite[Pair[I * 2]] = static_cast<WORD>(Pair[I * 2 + 1] + 1);
    return true;
}

void FindHats() {
    std::wstring Folder = std::wstring(DataDir) + L"\\hats\\";
    WIN32_FIND_DATAW Found = {};
    HANDLE Search = FindFirstFileW((Folder + L"*.png").c_str(), &Found);
    if (Search == INVALID_HANDLE_VALUE) return;
    do {
        Hats.push_back({Folder + Found.cFileName, nullptr, false});
    } while (FindNextFileW(Search, &Found));
    FindClose(Search);
}

//The looks of the teams built from folders (teams.h): per team its worms in roster order, a worm without a hat is drawn bare.
struct FLook { int Hat; float HeadSize; };
struct FTeam { std::string Name; std::vector<FLook> Worms; };
std::vector<FTeam> Looks;
size_t Placeholders = 0;
bool bSeen[MaxTeams + 1][MaxWorms + 1];

int RosterHat(const std::wstring& Path) {
    for (size_t I = Placeholders; I < Hats.size(); ++I)
        if (_wcsicmp(Hats[I].Path.c_str(), Path.c_str()) == 0) return static_cast<int>(I);
    Hats.push_back({Path, nullptr, false});
    return static_cast<int>(Hats.size() - 1);
}

//Reads every team folder again; called on the drawing thread when a match starts, so a changed roster or picture shows in the next match.
void LoadTeams() {
    for (size_t I = Placeholders; I < Hats.size(); ++I)
        if (Hats[I].Texture) Hats[I].Texture->Release();
    Hats.resize(Placeholders);
    Looks.clear();
    memset(bSeen, 0, sizeof(bSeen));
    for (const Teams::FTeam& Folder : Teams::Read(GameDir, &Logf)) {
        FTeam Team = {Folder.Name, {}};
        for (const Teams::FWorm& Worm : Folder.Worms) Team.Worms.push_back({Worm.Hat.empty() ? -1 : RosterHat(Worm.Hat), Worm.HeadSize});
        Looks.push_back(Team);
    }
}

//The look of a worm: from its team's folder when one has the team's name; with no team folders at all every worm gets a placeholder hat.
bool LookOf(DWORD Team, DWORD Index, FLook& Look) {
    if (Looks.empty()) {
        Look = {static_cast<int>((Team * 3 + Index) % (Placeholders ? Placeholders : 1)), 1.0f};
        return Placeholders > 0;
    }
    if (Team < 1 || Team > MaxTeams || Index < 1 || Index > MaxWorms) return false;
    char Name[TeamNameSize + 1] = {};
    memcpy(Name, reinterpret_cast<const BYTE*>(GameInfo + Delta) + InfoTeams + (Team - 1) * InfoTeamSize + InfoTeamName, TeamNameSize);
    const FTeam* Match = nullptr;
    for (const FTeam& Each : Looks)
        if (_stricmp(Each.Name.c_str(), Name) == 0) Match = &Each;
    if (!bSeen[Team][Index]) {
        bSeen[Team][Index] = true;
        Logf("team %u \"%s\" worm %u: %s", Team, Name, Index, !Match ? "no team folder with this name" : Index > Match->Worms.size() ? "not in the roster" : Match->Worms[Index - 1].Hat < 0 ? "no hat" : "hat from the roster");
    }
    if (!Match || Index > Match->Worms.size()) return false;
    Look = Match->Worms[Index - 1];
    return Look.Hat >= 0;
}

//Decode a picture file into a texture with premultiplied alpha and mip levels.
IDirect3DTexture9* LoadTexture(IDirect3DDevice9* Device, const wchar_t* Path) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IWICImagingFactory* Factory = nullptr;
    IWICBitmapDecoder* Decoder = nullptr;
    IWICBitmapFrameDecode* Frame = nullptr;
    IWICFormatConverter* Converter = nullptr;
    IDirect3DTexture9* Texture = nullptr;
    UINT W = 0, H = 0;
    HRESULT Hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Factory));
    if (SUCCEEDED(Hr)) Hr = Factory->CreateDecoderFromFilename(Path, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &Decoder);
    if (SUCCEEDED(Hr)) Hr = Decoder->GetFrame(0, &Frame);
    if (SUCCEEDED(Hr)) Hr = Factory->CreateFormatConverter(&Converter);
    if (SUCCEEDED(Hr)) Hr = Converter->Initialize(Frame, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
    if (SUCCEEDED(Hr)) Hr = Converter->GetSize(&W, &H);
    if (SUCCEEDED(Hr) && (W == 0 || H == 0 || W > 2048 || H > 2048)) Hr = E_FAIL;
    if (SUCCEEDED(Hr)) Hr = Device->CreateTexture(W, H, 0, D3DUSAGE_AUTOGENMIPMAP, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &Texture, nullptr);
    if (SUCCEEDED(Hr)) {
        D3DLOCKED_RECT Lock = {};
        Hr = Texture->LockRect(0, &Lock, nullptr, 0);
        if (SUCCEEDED(Hr)) {
            Hr = Converter->CopyPixels(nullptr, Lock.Pitch, Lock.Pitch * H, static_cast<BYTE*>(Lock.pBits));
            Texture->UnlockRect(0);
        }
        if (FAILED(Hr)) {
            Texture->Release();
            Texture = nullptr;
        }
    }
    if (Converter) Converter->Release();
    if (Frame) Frame->Release();
    if (Decoder) Decoder->Release();
    if (Factory) Factory->Release();
    if (!Texture) Logf("could not load %ls (0x%08lX)", Path, static_cast<unsigned long>(Hr));
    return Texture;
}

IDirect3DTexture9* HeldTexture(IDirect3DDevice9* Device, FHeldSheet& Held) {
    if (Held.bTried) return Held.Texture;
    Held.bTried = true;
    int Rows = (Held.Count + HeldColumns - 1) / HeldColumns;
    if (FAILED(Device->CreateTexture(Held.W * HeldColumns, Held.H * Rows, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &Held.Texture, nullptr))) return nullptr;
    D3DLOCKED_RECT Lock = {};
    if (FAILED(Held.Texture->LockRect(0, &Lock, nullptr, 0))) {
        Held.Texture->Release();
        return Held.Texture = nullptr;
    }
    for (int Y = 0; Y < Held.H * Rows; ++Y) memset(static_cast<BYTE*>(Lock.pBits) + Y * Lock.Pitch, 0, Held.W * HeldColumns * 4);
    for (int F = 0; F < Held.Count; ++F) {
        const BYTE* Box = Held.Frames[F];
        const BYTE* Pixel = Box + 4;
        for (int Y = Box[1]; Y < Box[3]; ++Y) {
            DWORD* Row = reinterpret_cast<DWORD*>(static_cast<BYTE*>(Lock.pBits) + (F / HeldColumns * Held.H + Y) * Lock.Pitch) + F % HeldColumns * Held.W;
            for (int X = Box[0]; X < Box[2]; ++X, ++Pixel) {
                const BYTE* Colour = Held.Palette + *Pixel * 3;
                if (*Pixel) Row[X] = 0xFF000000 | Colour[0] << 16 | Colour[1] << 8 | Colour[2];
            }
        }
    }
    Held.Texture->UnlockRect(0);
    return Held.Texture;
}

//Which frame of a sheet WA shows for a phase (0 to 0x10000 over the animation): its sprite blit 0x56B080 and frame lookup 0x4FAD30.
int FrameAt(DWORD Sprite, DWORD Phase, const FSheet& Sheet) {
    long At = static_cast<long>(Phase);
    if (Sprite & SpriteReverse) {
        At = 0x10000 - At;
        DWORD Id = Sprite & 0xFFFF;
        if (Id >= FirstShortReverse && Id <= LastShortReverse) At = At * 8 / 9;
    }
    if (Sheet.Play & PlayLoops) At &= 0xFFFF;
    else if (At < 0) At = 0;
    else if (At >= 0x10000) At = 0xFFFF;
    if (Sheet.Play & PlayThereAndBack) {
        At = (At & 0xFFFF) * 2;
        if (At >= 0x10000) At = 0x1FFFE - At;
    }
    int Index = static_cast<int>((At * Sheet.Count) >> 16);
    return Index < 0 ? 0 : Index < Sheet.Count ? Index : Sheet.Count - 1;
}

//Cut a polygon down to the side of a line where X * Nx + Y * Ny <= Distance.
int ClipPolygon(const FVertex* In, int Count, float Nx, float Ny, float Distance, FVertex* Out) {
    int Kept = 0;
    for (int I = 0; I < Count; ++I) {
        const FVertex& A = In[I];
        const FVertex& B = In[(I + 1) % Count];
        float Da = A.X * Nx + A.Y * Ny - Distance, Db = B.X * Nx + B.Y * Ny - Distance;
        if (Da <= 0) Out[Kept++] = A;
        if ((Da <= 0) != (Db <= 0)) {
            float T = Da / (Da - Db);
            Out[Kept++] = {A.X + (B.X - A.X) * T, A.Y + (B.Y - A.Y) * T, 0.0f, 1.0f, A.U + (B.U - A.U) * T, A.V + (B.V - A.V) * T};
        }
    }
    return Kept;
}

void DrawHat(IDirect3DDevice9* Device, const FWormDraw& Draw, float Scale, float CentreX, float CentreY, bool bOnPixels) {
    WORD Slot = SheetOfSprite[Draw.Sprite & 0xFFFF];
    if (!Slot) return;
    const FSheet& Sheet = Sheets[Slot - 1];
    int Frame = FrameAt(Draw.Sprite, Draw.Phase, Sheet);
    const FTrackFrame& Track = Sheet.Frames[Frame];
    if (Track.Flags & FlagNoHead) return;
    FLook Look = {};
    if (!LookOf(Draw.Team, Draw.Index, Look)) return;
    FHat& Hat = Hats[Look.Hat];
    if (!Hat.bTried) {
        Hat.bTried = true;
        Hat.Texture = LoadTexture(Device, Hat.Path.c_str());
        if (!Hat.Texture) Logf("hat picture not found or not readable: %ls", Hat.Path.c_str());
    }
    if (!Hat.Texture) return;

    //The picture as a square on the sprite's canvas, turned with the head.
    float HeadX = Track.X / 16.0f, HeadY = Track.Y / 16.0f, Half = Track.Radius / HeadShare * Look.HeadSize;
    float Turn = Track.Tilt / 100.0f * 3.14159265f / 180.0f, Cos = cosf(Turn), Sin = sinf(Turn);
    const float Corner[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
    FVertex Square[4], Shape[8];
    for (int I = 0; I < 4; ++I) {
        float X = Corner[I][0] * Half, Y = Corner[I][1] * Half;
        Square[I] = {HeadX + X * Cos - Y * Sin, HeadY + X * Sin + Y * Cos, 0.0f, 1.0f, (Corner[I][0] + 1) / 2, (Corner[I][1] + 1) / 2};
    }
    int Count = 4;
    if (Track.Flags & FlagClipped) {
        float Angle = Track.ClipAngle / 100.0f * 3.14159265f / 180.0f;
        Count = ClipPolygon(Square, 4, -sinf(Angle), cosf(Angle), Track.ClipDistance / 16.0f, Shape);
    } else {
        memcpy(Shape, Square, sizeof(Square));
    }
    if (Count < 3) return;

    //Canvas to world (the canvas is centred on the worm, flipped when it faces the other way), then world to window.
    float WorldX = Draw.X / 65536.0f - Sheet.W / 2.0f, WorldY = Draw.Y / 65536.0f - Sheet.H / 2.0f;
    float CameraX = Draw.CameraX / 65536.0f, CameraY = Draw.CameraY / 65536.0f;
    if (bOnPixels) {
        //WA places a sprite on whole pixels.
        WorldX = static_cast<float>((Draw.X >> 16) - Sheet.W / 2);
        WorldY = static_cast<float>((Draw.Y >> 16) - Sheet.H / 2);
        CameraX = static_cast<float>(Draw.CameraX >> 16);
        CameraY = static_cast<float>(Draw.CameraY >> 16);
    }
    auto ToTarget = [&](FVertex* Points, int Number) {
        for (int I = 0; I < Number; ++I) {
            float X = Draw.Sprite & SpriteMirror ? Sheet.W - Points[I].X : Points[I].X;
            Points[I].X = (WorldX + X - CameraX) * Scale + CentreX - 0.5f;
            Points[I].Y = (WorldY + Points[I].Y - CameraY) * Scale + CentreY - 0.5f;
        }
    };
    ToTarget(Shape, Count);
    Device->SetTexture(0, Hat.Texture);
    Device->DrawPrimitiveUP(D3DPT_TRIANGLEFAN, Count - 2, Shape, sizeof(FVertex));

    //What the worm holds goes back over the hat: the frame's own pixels, one to one.
    if (!Sheet.Held) return;
    FHeldSheet& Held = HeldSheets[Sheet.Held - 1];
    const BYTE* Box = Held.Frames[Frame];
    if (Box[0] == Box[2] || !HeldTexture(Device, Held)) return;
    float TexW = static_cast<float>(Held.W * HeldColumns), TexH = static_cast<float>(Held.H * ((Held.Count + HeldColumns - 1) / HeldColumns));
    float CellX = static_cast<float>(Frame % HeldColumns * Held.W), CellY = static_cast<float>(Frame / HeldColumns * Held.H);
    FVertex Part[4];
    for (int I = 0; I < 4; ++I) {
        float X = Box[Corner[I][0] < 0 ? 0 : 2], Y = Box[Corner[I][1] < 0 ? 1 : 3];
        Part[I] = {X, Y, 0.0f, 1.0f, (CellX + X) / TexW, (CellY + Y) / TexH};
    }
    ToTarget(Part, 4);
    Device->SetTexture(0, Held.Texture);
    Device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    Device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    Device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    Device->DrawPrimitiveUP(D3DPT_TRIANGLEFAN, 2, Part, sizeof(FVertex));
    Device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    Device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    Device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
}

void ReleasePixelLayer() {
    if (PixelLayer) PixelLayer->Release();
    PixelLayer = nullptr;
}

IDirect3DSurface9* PixelLayerSurface(IDirect3DDevice9* Device, int W, int H) {
    if (PixelLayer && (PixelLayerW != W || PixelLayerH != H)) ReleasePixelLayer();
    if (!PixelLayer && FAILED(Device->CreateTexture(W, H, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &PixelLayer, nullptr))) return nullptr;
    PixelLayerW = W;
    PixelLayerH = H;
    IDirect3DSurface9* Surface = nullptr;
    PixelLayer->GetSurfaceLevel(0, &Surface);
    return Surface;
}

void DrawOverlay(IDirect3DDevice9* Device, IDirect3DSurface9* Target) {
    if (!Pending.empty()) {
        //Worms are drawn again after a while without any: a match has started.
        if (!ShownAt || GetTickCount() - ShownAt > MatchGap) LoadTeams();
        Shown.swap(Pending);
        Pending.clear();
        ShownAt = GetTickCount();
    }
    if (Shown.empty() || GetTickCount() - ShownAt > StaleAfter || Hats.empty()) return;
    FWkZoomFrame Frame = {};
    GetFrame(&Frame);
    D3DSURFACE_DESC Desc = {};
    if (!Frame.bActive || Frame.LogicalW < 2 || FAILED(Target->GetDesc(&Desc))) return;
    if (!SavedState && FAILED(Device->CreateStateBlock(D3DSBT_ALL, &SavedState))) return;
    float Scale = static_cast<float>(Desc.Width) / Frame.LogicalW;

    IDirect3DSurface9* OldTarget = nullptr;
    IDirect3DSurface9* OldDepth = nullptr;
    IDirect3DSurface9* Layer = bSmooth ? nullptr : PixelLayerSurface(Device, Frame.LogicalW, Frame.LogicalH);
    Device->GetRenderTarget(0, &OldTarget);
    Device->GetDepthStencilSurface(&OldDepth);
    SavedState->Capture();
    Device->SetDepthStencilSurface(nullptr);
    Device->SetRenderTarget(0, Layer ? Layer : Target);
    D3DVIEWPORT9 Viewport = {0, 0, Desc.Width, Desc.Height, 0.0f, 1.0f};
    if (!Layer) Device->SetViewport(&Viewport);
    if (SUCCEEDED(Device->BeginScene())) {
        Device->SetVertexShader(nullptr);
        Device->SetPixelShader(nullptr);
        Device->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
        Device->SetTexture(1, nullptr);
        Device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        Device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        Device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        Device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        Device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
        Device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
        Device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        Device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
        Device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        Device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        Device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
        Device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        Device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        Device->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
        Device->SetRenderState(D3DRS_ZENABLE, FALSE);
        Device->SetRenderState(D3DRS_LIGHTING, FALSE);
        Device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        Device->SetRenderState(D3DRS_CLIPPING, TRUE);
        Device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        Device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        Device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
        Device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        Device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
        Device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        Device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        Device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        Device->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
        Device->SetRenderState(D3DRS_FOGENABLE, FALSE);
        Device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        if (Layer) {
            Device->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
            for (const FWormDraw& Draw : Shown) DrawHat(Device, Draw, 1.0f, static_cast<float>(Frame.LogicalW / 2), static_cast<float>(Frame.LogicalH / 2), true);
            Device->SetRenderTarget(0, Target);
            Device->SetViewport(&Viewport);
            Device->SetTexture(0, PixelLayer);
            Device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
            Device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
            Device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
            float Right = Desc.Width - 0.5f, Bottom = Desc.Height - 0.5f;
            const FVertex Whole[4] = {{-0.5f, -0.5f, 0, 1, 0, 0}, {Right, -0.5f, 0, 1, 1, 0}, {Right, Bottom, 0, 1, 1, 1}, {-0.5f, Bottom, 0, 1, 0, 1}};
            Device->DrawPrimitiveUP(D3DPT_TRIANGLEFAN, 2, Whole, sizeof(FVertex));
        } else {
            for (const FWormDraw& Draw : Shown) DrawHat(Device, Draw, Scale, Desc.Width / 2.0f, Desc.Height / 2.0f, false);
        }
        Device->EndScene();
    }
    SavedState->Apply();
    Device->SetDepthStencilSurface(OldDepth);
    if (OldDepth) OldDepth->Release();
    if (Layer) Layer->Release();
    if (OldTarget) {
        Device->SetRenderTarget(0, OldTarget);
        OldTarget->Release();
    }
    if (!bReported) {
        bReported = true;
        Logf("drawing hats: %u worms, window %ux%u, logical %dx%d", static_cast<unsigned>(Shown.size()), Desc.Width, Desc.Height, Frame.LogicalW, Frame.LogicalH);
    }
}

void __cdecl Overlay(EWkZoomEvent Event, IDirect3DDevice9* Device, IDirect3DSurface9* Target, void*) {
    if (Event == EWkZoomEvent::Release) {
        if (SavedState) SavedState->Release();
        SavedState = nullptr;
        ReleasePixelLayer();
    } else if (Event == EWkZoomEvent::Draw && Device && Target) {
        DrawOverlay(Device, Target);
    }
}

//WA is about to draw a worm: eax is the worm.
int __cdecl OnWorm(FWkHudCall* Call) {
    CurrentWorm = reinterpret_cast<BYTE*>(Call->Regs->Eax);
    return 0;
}

//The worm's sprite is queued: args = layer, x, sprite, frame; eax = y.
int __cdecl OnWormSprite(FWkHudCall* Call) {
    if (!CurrentWorm) return 0;
    BYTE* Session = *reinterpret_cast<BYTE**>(SessionAddress + Delta);
    BYTE* Runtime = Session ? Field<BYTE*>(Session, SessionRuntime) : nullptr;
    BYTE* World = Runtime ? Field<BYTE*>(Runtime, RuntimeWorld) : nullptr;
    if (!World) return 0;
    FWormDraw Draw = {CurrentWorm, Field<DWORD>(CurrentWorm, WormTeam), Field<DWORD>(CurrentWorm, WormIndex), Call->Args[2], Call->Args[3], static_cast<long>(Call->Args[1]), static_cast<long>(Call->Regs->Eax),
                      Field<long>(World, WorldCameraX), Field<long>(World, WorldCameraY)};
    if (LogLeft > 0) {
        --LogLeft;
        Logf("worm %p sprite %lu flags %05lX phase %05lX at %lu ms", static_cast<void*>(Draw.Worm), Draw.Sprite & 0xFFFF, Draw.Sprite >> 16, Draw.Phase, GetTickCount());
    }
    //A worm seen twice before the frame is shown keeps its latest place.
    for (FWormDraw& Old : Pending) {
        if (Old.Worm != Draw.Worm) continue;
        Old = Draw;
        return 0;
    }
    if (Pending.size() < 64) Pending.push_back(Draw);
    return 0;
}

//The other modules may load after this one: wait for them, then hook in.
DWORD WINAPI Connect(LPVOID) {
    HMODULE Hud = nullptr, Zoom = nullptr;
    for (int Try = 0; Try < 200 && !(Hud && Zoom); ++Try) {
        Hud = GetModuleHandleA("wkHud.dll");
        Zoom = GetModuleHandleA("wkZoom.dll");
        if (!(Hud && Zoom)) Sleep(50);
    }
    if (!Hud || !Zoom) {
        Logf("wkHud.dll and wkZoom.dll are needed and were not loaded; no hats");
        return 0;
    }
    auto Find = reinterpret_cast<int (__cdecl*)(const char*, int)>(GetProcAddress(Hud, "wkHud_Find"));
    auto SetCallback = reinterpret_cast<void (__cdecl*)(int, FWkHudCallback, void*)>(GetProcAddress(Hud, "wkHud_SetCallback"));
    auto AddOverlay = reinterpret_cast<int (__cdecl*)(FWkZoomOverlay, void*, int)>(GetProcAddress(Zoom, "wkZoom_AddOverlay"));
    GetFrame = reinterpret_cast<void (__cdecl*)(FWkZoomFrame*)>(GetProcAddress(Zoom, "wkZoom_GetFrame"));
    if (!Find || !SetCallback || !AddOverlay || !GetFrame) {
        Logf("wkHud.dll or wkZoom.dll is an older build without what wkSkin needs; no hats");
        return 0;
    }
    int WormSite = Find("worm.sprite", 0), SpriteSite = Find("worm.sprite.draw", 0);
    if (WormSite < 0 || SpriteSite < 0 || !AddOverlay(&Overlay, nullptr, OverlayOrder)) {
        Logf("could not hook the worm drawing (sites %d, %d); no hats", WormSite, SpriteSite);
        return 0;
    }
    SetCallback(WormSite, &OnWorm, nullptr);
    SetCallback(SpriteSite, &OnWormSprite, nullptr);
    Logf("hooked: %u sheets tracked, %u with something held, %u hats", static_cast<unsigned>(Sheets.size()), static_cast<unsigned>(HeldSheets.size()), static_cast<unsigned>(Hats.size()));
    return 0;
}

void Install() {
    wchar_t Exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, Exe, MAX_PATH);
    if (wchar_t* Slash = wcsrchr(Exe, L'\\')) {
        *Slash = 0;
        swprintf_s(DataDir, L"%s\\wkSkin", Exe);
        wcscpy_s(GameDir, Exe);
        snprintf(LogPath, sizeof(LogPath), "%ls\\wkSkin.log", Exe);
    }
    DeleteFileA(LogPath);
    Delta = reinterpret_cast<DWORD>(GetModuleHandleA(nullptr)) - ImageBase;
    Logf("wkSkin loaded");
    //The team list comes first: WA reads its team file early, and this works with the hats turned off.
    Teams::Install(GameDir, &Logf);
    Voice::Install(GameDir, &Logf);
    //Settings, under "skin" in User\\settings.json: "off": 1 draws nothing, "log": 1 logs the first sprites drawn, "smooth": 1 draws hats at window sharpness.
    if (WkSetting("skin", "off", 0) == 1) return Logf("turned off in settings.json");
    if (WkSetting("skin", "log", 0) == 1) LogLeft = 4000;
    bSmooth = WkSetting("skin", "smooth", 0) == 1;
    if (!LoadTrack()) return Logf("no usable head.wktrack in the wkSkin folder; no hats");
    LoadHeld();
    FindHats();
    Placeholders = Hats.size();
    if (HANDLE Thread = CreateThread(nullptr, 0, &Connect, nullptr, 0, nullptr)) CloseHandle(Thread);
}
}

BOOL WINAPI DllMain(HINSTANCE Instance, DWORD Reason, LPVOID) {
    if (Reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(Instance);
        Install();
    }
    return TRUE;
}
