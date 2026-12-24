//wkZoom zooms the match view of Worms Armageddon 3.8.1 (windowed, Direct3D 9 renderers).
//WA draws a match at a "logical" size it reads from its display object every frame.
//We make it allocate the match larger than the window, then move that logical size: smaller is zoom in, larger is zoom out.
//The used part of the frame is stretched over the window at present time.
//Zoom is driven through the exported wkZoom_* functions, and the mouse wheel is one caller of them.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "wkZoom.h"
#include "../../common/settings.h"

extern "C" void __cdecl WkZoomBeforeGame();
extern "C" void __cdecl WkZoomAfterGame();
extern "C" void* WkZoomRunGame = nullptr;
extern "C" void* WkZoomReturn = nullptr;

namespace {
//Addresses in WA.exe 3.8.1 as linked at 0x400000.
//The image is relocated at run time.
const DWORD ImageBase = 0x400000;
const DWORD CallRunGame = 0x4EC658; //The front end's call that runs a whole match.
const DWORD RunGame = 0x572F50;
const DWORD MatchWidth = 0x88C7EC; //Resolution the match is about to be created with.
const DWORD MatchHeight = 0x88C7F0;
const DWORD SessionAddress = 0x7A0884; //GameSession*, null outside a match.
const DWORD WindowedAddress = 0x7A084C;
const DWORD SessionRuntime = 0xA0, RuntimeWorld = 0x488, WorldDisplay = 0x4;
const DWORD DisplayW = 0x3548, DisplayH = 0x354C, DisplayClipR = 0x3558, DisplayClipB = 0x355C;
const DWORD DisplayCX = 0x3560, DisplayCY = 0x3564;

//Settings, under "zoom" in User\\settings.json.
const char* const OptionOff = "off"; //1 means the module does nothing.
const char* const OptionOut = "out_percent"; //How far out the view can go, 100 to 400, default 200.
const int MaxAlloc = 8192;
const int MinLogicalH = 360;
const float MaxZoom = 4.0f;
const float Ladder[] = {0.25f, 0.33334f, 0.5f, 0.66667f, 0.75f, 1.0f, 1.25f, 1.5f, 2.0f, 3.0f, 4.0f};
const double SmoothSeconds = 0.07;

HMODULE SelfModule = nullptr;
char LogPath[MAX_PATH] = "";
DWORD Delta = 0;
bool bSupported = false;

bool bInMatch = false;
bool bInflated = false;
int RealW = 0, RealH = 0; //The player's resolution: the window's client size.
int AllocW = 0, AllocH = 0; //What WA allocated the match with.
volatile LONG TargetBits = 0x3F800000; //Requested zoom as float bits, written from any thread.
double ShownW = 0; //Logical width now on screen, eased toward the target.
LARGE_INTEGER LastTick = {};
int WheelRest = 0;
//Other modules' drawing over the stretched frame, lowest Order first.
struct FOverlay { FWkZoomOverlay Callback; void* User; int Order; };
const int MaxOverlays = 8;
const int MainOverlayOrder = 100; //Where wkZoom_SetOverlay's overlay sits among the others.
FOverlay Overlays[MaxOverlays] = {};
int OverlayCount = 0;

void RunOverlays(EWkZoomEvent Event, IDirect3DDevice9* Device, IDirect3DSurface9* Target) {
    for (int I = 0; I < OverlayCount; ++I)
        if (Overlays[I].Callback) Overlays[I].Callback(Event, Device, Target, Overlays[I].User);
}
void** DeviceVtable = nullptr; //Set once a Direct3D 9 device is hooked.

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

template <class T> T* At(DWORD Address) {
    return reinterpret_cast<T*>(Address + Delta);
}

DWORD ReadOption(const char* Name, DWORD Fallback) {
    return static_cast<DWORD>(WkSetting("zoom", Name, static_cast<int>(Fallback)));
}

//Zoom state.

float GetTargetZoom() {
    LONG Bits = TargetBits;
    float Zoom;
    memcpy(&Zoom, &Bits, sizeof(Zoom));
    return Zoom;
}

float GetMinZoom() {
    return AllocW > 0 && RealW > 0 ? static_cast<float>(RealW) / static_cast<float>(AllocW) : 1.0f;
}

float GetMaxZoom() {
    float ByHeight = RealH > 0 ? static_cast<float>(RealH) / MinLogicalH : 1.0f;
    return ByHeight < MaxZoom ? ByHeight : MaxZoom;
}

void SetTarget(float Zoom) {
    if (!(Zoom == Zoom)) return;
    if (bInMatch) {
        if (Zoom < GetMinZoom()) Zoom = GetMinZoom();
        if (Zoom > GetMaxZoom()) Zoom = GetMaxZoom();
    }
    LONG Bits;
    memcpy(&Bits, &Zoom, sizeof(Bits));
    InterlockedExchange(&TargetBits, Bits);
}

//Moves along the ladder of zoom levels: positive is in, negative is out.
void StepTarget(int Notches) {
    float Zoom = GetTargetZoom();
    const int Count = sizeof(Ladder) / sizeof(Ladder[0]);
    for (; Notches > 0; --Notches) {
        float Next = Zoom;
        for (int I = 0; I < Count; ++I)
            if (Ladder[I] > Zoom * 1.01f) { Next = Ladder[I]; break; }
        Zoom = Next;
    }
    for (; Notches < 0; ++Notches) {
        float Next = Zoom;
        for (int I = Count - 1; I >= 0; --I)
            if (Ladder[I] < Zoom * 0.99f) { Next = Ladder[I]; break; }
        Zoom = Next;
    }
    SetTarget(Zoom);
}

int Even(double Value) {
    return static_cast<int>(Value / 2.0 + 0.5) * 2;
}

int LogicalWFor(float Zoom) {
    int W = Even(RealW / Zoom);
    if (W > AllocW) W = AllocW;
    if (W < 2) W = 2;
    return W;
}

int LogicalHFor(int W) {
    int H = Even(static_cast<double>(W) * RealH / RealW);
    if (H > AllocH) H = AllocH;
    if (H < 2) H = 2;
    return H;
}

//Returns the match's display object, or null while there is none.
//The pointers are unset early in loading.
BYTE* FindDisplay() {
    __try {
        BYTE* Session = *At<BYTE*>(SessionAddress);
        if (!Session) return nullptr;
        BYTE* Runtime = *reinterpret_cast<BYTE**>(Session + SessionRuntime);
        if (!Runtime) return nullptr;
        BYTE* World = *reinterpret_cast<BYTE**>(Runtime + RuntimeWorld);
        if (!World) return nullptr;
        BYTE* Display = *reinterpret_cast<BYTE**>(World + WorldDisplay);
        if (!Display) return nullptr;
        int W = *reinterpret_cast<int*>(Display + DisplayW), H = *reinterpret_cast<int*>(Display + DisplayH);
        if (W < 2 || H < 2 || W > AllocW || H > AllocH) return nullptr;
        return Display;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

void WriteLogical(BYTE* Display, int W, int H) {
    *reinterpret_cast<int*>(Display + DisplayW) = W;
    *reinterpret_cast<int*>(Display + DisplayH) = H;
    *reinterpret_cast<int*>(Display + DisplayClipR) = W;
    *reinterpret_cast<int*>(Display + DisplayClipB) = H;
    *reinterpret_cast<int*>(Display + DisplayCX) = W / 2;
    *reinterpret_cast<int*>(Display + DisplayCY) = H / 2;
}

//Eases the logical size toward the requested zoom.
//Called once per frame after it was presented.
void Advance(BYTE* Display) {
    LARGE_INTEGER Now, Frequency;
    QueryPerformanceCounter(&Now);
    QueryPerformanceFrequency(&Frequency);
    double DeltaTime = LastTick.QuadPart ? static_cast<double>(Now.QuadPart - LastTick.QuadPart) / Frequency.QuadPart : 0.0;
    LastTick = Now;
    int Goal = LogicalWFor(GetTargetZoom());
    if (ShownW <= 0 || DeltaTime > 0.25) ShownW = Goal;
    ShownW += (Goal - ShownW) * (1.0 - exp(-DeltaTime / SmoothSeconds));
    int W = Even(ShownW);
    if (W - Goal < 4 && Goal - W < 4) {
        W = Goal;
        ShownW = Goal;
    }
    int H = LogicalHFor(W);
    if (*reinterpret_cast<int*>(Display + DisplayW) != W || *reinterpret_cast<int*>(Display + DisplayH) != H)
        WriteLogical(Display, W, H);
}

//Match start and end.

void BeforeGame() {
    bInMatch = false;
    bInflated = false;
    if (ReadOption(OptionOff, 0) == 1) return;
    RealW = *At<int>(MatchWidth);
    RealH = *At<int>(MatchHeight);
    if (RealW < 320 || RealH < 200 || RealW > MaxAlloc || RealH > MaxAlloc) return;
    if (!DeviceVtable) {
        Logf("no Direct3D 9 renderer in use; zoom is unavailable");
        return;
    }
    AllocW = RealW;
    AllocH = RealH;
    if (*At<int>(WindowedAddress)) {
        DWORD Percent = ReadOption(OptionOut, 200);
        if (Percent < 100) Percent = 100;
        if (Percent > 400) Percent = 400;
        double Factor = Percent / 100.0;
        if (RealW * Factor > MaxAlloc) Factor = static_cast<double>(MaxAlloc) / RealW;
        if (RealH * Factor > MaxAlloc) Factor = static_cast<double>(MaxAlloc) / RealH;
        AllocW = Even(RealW * Factor);
        AllocH = Even(RealH * Factor);
        if (AllocW < RealW) AllocW = RealW;
        if (AllocH < RealH) AllocH = RealH;
    }
    bInflated = AllocW != RealW || AllocH != RealH;
    *At<int>(MatchWidth) = AllocW;
    *At<int>(MatchHeight) = AllocH;
    bInMatch = true;
    ShownW = 0;
    LastTick.QuadPart = 0;
    WheelRest = 0;
    SetTarget(1.0f);
    Logf("match starting: window %dx%d, allocated %dx%d, zoom %.2f to %.2f", RealW, RealH, AllocW, AllocH, GetMinZoom(), GetMaxZoom());
}

void AfterGame() {
    if (!bInMatch) return;
    bInMatch = false;
    bInflated = false;
    *At<int>(MatchWidth) = RealW;
    *At<int>(MatchHeight) = RealH;
    Logf("match over: resolution back to %dx%d", RealW, RealH);
}

//Window and input.

typedef BOOL (WINAPI* FSetWindowPosFn)(HWND, HWND, int, int, int, int, UINT);
typedef BOOL (WINAPI* FGetMessageFn)(LPMSG, HWND, UINT, UINT);
typedef BOOL (WINAPI* FPeekMessageFn)(LPMSG, HWND, UINT, UINT, UINT);
typedef FARPROC (WINAPI* FGetProcAddressFn)(HMODULE, LPCSTR);
FSetWindowPosFn NextSetWindowPos = SetWindowPos;
FGetMessageFn NextGetMessageA = GetMessageA;
FPeekMessageFn NextPeekMessageA = PeekMessageA;
FGetProcAddressFn NextGetProcAddress = GetProcAddress;

//WA sizes its window for the allocated match.
//This keeps the window at the player's resolution instead.
BOOL WINAPI HookedSetWindowPos(HWND Window, HWND After, int X, int Y, int W, int H, UINT Flags) {
    if (bInMatch && bInflated && !(Flags & SWP_NOSIZE) && Window && GetAncestor(Window, GA_ROOT) == Window) {
        RECT Big = {0, 0, AllocW, AllocH};
        DWORD Style = static_cast<DWORD>(GetWindowLongA(Window, GWL_STYLE)), ExStyle = static_cast<DWORD>(GetWindowLongA(Window, GWL_EXSTYLE));
        AdjustWindowRectEx(&Big, Style, FALSE, ExStyle);
        bool bFramedSize = W == Big.right - Big.left && H == Big.bottom - Big.top;
        if (bFramedSize || (W == AllocW && H == AllocH)) {
            int Dw = AllocW - RealW, Dh = AllocH - RealH;
            W -= Dw;
            H -= Dh;
            if (!(Flags & SWP_NOMOVE)) {
                X += Dw / 2;
                Y += Dh / 2;
            }
        }
    }
    return NextSetWindowPos(Window, After, X, Y, W, H, Flags);
}

void Pumped(MSG* Msg) {
    if (!bInMatch || Msg->message != WM_MOUSEWHEEL) return;
    WheelRest += GET_WHEEL_DELTA_WPARAM(Msg->wParam);
    int Notches = WheelRest / WHEEL_DELTA;
    WheelRest -= Notches * WHEEL_DELTA;
    if (Notches) StepTarget(Notches);
}

BOOL WINAPI HookedGetMessageA(LPMSG Msg, HWND Window, UINT FilterMin, UINT FilterMax) {
    BOOL R = NextGetMessageA(Msg, Window, FilterMin, FilterMax);
    if (R > 0 && Msg) Pumped(Msg);
    return R;
}

BOOL WINAPI HookedPeekMessageA(LPMSG Msg, HWND Window, UINT FilterMin, UINT FilterMax, UINT Remove) {
    BOOL R = NextPeekMessageA(Msg, Window, FilterMin, FilterMax, Remove);
    if (R && Msg && (Remove & PM_REMOVE)) Pumped(Msg);
    return R;
}

//Direct3D 9.

typedef HRESULT (STDMETHODCALLTYPE* FPresentFn)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
typedef HRESULT (STDMETHODCALLTYPE* FResetFn)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
typedef HRESULT (STDMETHODCALLTYPE* FCreateDeviceFn)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
typedef IDirect3D9* (WINAPI* FCreateFn)(UINT);
const int SlotCreateDevice = 16, SlotReset = 16, SlotPresent = 17;

void** D3dVtable = nullptr;
FPresentFn OriginalPresent = nullptr;
FResetFn OriginalReset = nullptr;
FCreateDeviceFn OriginalCreateDevice = nullptr;
FCreateFn RealCreate = nullptr;
IDirect3DSwapChain9* Chain = nullptr;
HWND ChainWindow = nullptr;
UINT ChainW = 0, ChainH = 0;
bool bReportedFailure = false, bReportedSuccess = false, bReportedMismatch = false;

template <class T> void SafeRelease(T*& P) {
    if (P) { P->Release(); P = nullptr; }
}

void DropChain() {
    SafeRelease(Chain);
    ChainWindow = nullptr;
    ChainW = ChainH = 0;
}

void ReportFailure(const char* What, HRESULT Hr) {
    if (!bReportedFailure) {
        bReportedFailure = true;
        Logf("%s failed: 0x%08lX; WA's own present is used", What, static_cast<unsigned long>(Hr));
    }
}

//Stretches the used top-left part of WA's back buffer over the whole window and presents that.
HRESULT PresentPart(IDirect3DDevice9* Device, HWND Window, UINT Interval, int PartW, int PartH) {
    RECT Rc = {};
    if (!GetClientRect(Window, &Rc) || Rc.right <= 0 || Rc.bottom <= 0) return E_FAIL;
    UINT W = Rc.right, H = Rc.bottom;
    if (!Chain || ChainWindow != Window || ChainW != W || ChainH != H) {
        DropChain();
        D3DPRESENT_PARAMETERS Params = {};
        Params.Windowed = TRUE;
        Params.SwapEffect = D3DSWAPEFFECT_COPY;
        Params.BackBufferFormat = D3DFMT_UNKNOWN;
        Params.BackBufferWidth = W;
        Params.BackBufferHeight = H;
        Params.BackBufferCount = 1;
        Params.hDeviceWindow = Window;
        Params.PresentationInterval = Interval;
        HRESULT Hr = Device->CreateAdditionalSwapChain(&Params, &Chain);
        if (FAILED(Hr)) {
            Chain = nullptr;
            ReportFailure("CreateAdditionalSwapChain", Hr);
            return Hr;
        }
        ChainWindow = Window;
        ChainW = W;
        ChainH = H;
    }
    IDirect3DSurface9* Source = nullptr;
    IDirect3DSurface9* Dest = nullptr;
    HRESULT Hr = Device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &Source);
    if (SUCCEEDED(Hr)) Hr = Chain->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &Dest);
    RECT Part = {0, 0, PartW, PartH};
    //Whole-number enlargements stay unfiltered.
    //Anything else would drop or double pixels unevenly.
    bool bWhole = static_cast<int>(W) % PartW == 0 && static_cast<int>(H) % PartH == 0;
    if (SUCCEEDED(Hr)) Hr = Device->StretchRect(Source, &Part, Dest, nullptr, bWhole ? D3DTEXF_POINT : D3DTEXF_LINEAR);
    if (SUCCEEDED(Hr)) RunOverlays(EWkZoomEvent::Draw, Device, Dest);
    SafeRelease(Source);
    SafeRelease(Dest);
    if (FAILED(Hr)) {
        ReportFailure("StretchRect", Hr);
        return Hr;
    }
    Hr = Chain->Present(nullptr, nullptr, nullptr, nullptr, 0);
    if (SUCCEEDED(Hr) && !bReportedSuccess) {
        bReportedSuccess = true;
        Logf("presenting a %dx%d view into the %ux%u window", PartW, PartH, W, H);
    }
    return Hr;
}

HRESULT STDMETHODCALLTYPE HookedPresent(IDirect3DDevice9* Device, const RECT* Src, const RECT* Dst, HWND Window, const RGNDATA* Dirty) {
    BYTE* Display = bInMatch && !Src && !Dst && !Window ? FindDisplay() : nullptr;
    if (Display) {
        int W = *reinterpret_cast<int*>(Display + DisplayW), H = *reinterpret_cast<int*>(Display + DisplayH);
        IDirect3DSwapChain9* Implicit = nullptr;
        D3DPRESENT_PARAMETERS Params = {};
        bool bUsable = false;
        if (SUCCEEDED(Device->GetSwapChain(0, &Implicit)) && Implicit) {
            bUsable = SUCCEEDED(Implicit->GetPresentParameters(&Params)) && Params.Windowed
                && static_cast<int>(Params.BackBufferWidth) == AllocW && static_cast<int>(Params.BackBufferHeight) == AllocH;
            Implicit->Release();
            if (!bUsable && !bReportedMismatch) {
                bReportedMismatch = true;
                Logf("back buffer %ux%u (windowed %d) is not the allocated size; zoom is idle", Params.BackBufferWidth, Params.BackBufferHeight, Params.Windowed);
            }
        }
        if (bUsable) {
            HRESULT Hr = S_OK;
            bool bWholeFrame = W == AllocW && H == AllocH && !bInflated;
            if (bWholeFrame) {
                if (Chain) DropChain();
                Hr = OriginalPresent(Device, Src, Dst, Window, Dirty);
            } else {
                Hr = PresentPart(Device, Params.hDeviceWindow, Params.PresentationInterval, W, H);
                //Device loss goes back to WA, which resets.
                //Any other failure falls back to its own present.
                if (FAILED(Hr) && Hr != D3DERR_DEVICELOST && Hr != D3DERR_DEVICENOTRESET) {
                    DropChain();
                    Hr = OriginalPresent(Device, Src, Dst, Window, Dirty);
                }
            }
            Advance(Display);
            return Hr;
        }
    }
    if (Chain) DropChain();
    return OriginalPresent(Device, Src, Dst, Window, Dirty);
}

//An additional swap chain left alive makes Reset fail, so it goes first.
HRESULT STDMETHODCALLTYPE HookedReset(IDirect3DDevice9* Device, D3DPRESENT_PARAMETERS* Params) {
    DropChain();
    RunOverlays(EWkZoomEvent::Release, Device, nullptr);
    return OriginalReset(Device, Params);
}

bool PatchSlots(void** Slots, int Count, void** Replacements, void** Originals) {
    DWORD Old = 0;
    if (!VirtualProtect(Slots, Count * sizeof(void*), PAGE_READWRITE, &Old)) return false;
    for (int I = 0; I < Count; ++I) {
        Originals[I] = Slots[I];
        Slots[I] = Replacements[I];
    }
    DWORD Ignored = 0;
    VirtualProtect(Slots, Count * sizeof(void*), Old, &Ignored);
    return true;
}

void HookDevice(IDirect3DDevice9* Device) {
    void** Vtable = *reinterpret_cast<void***>(Device);
    if (Vtable == DeviceVtable) return;
    if (DeviceVtable) {
        Logf("a second kind of Direct3D device appeared; left alone");
        return;
    }
    void* Replacements[2] = {reinterpret_cast<void*>(&HookedReset), reinterpret_cast<void*>(&HookedPresent)};
    void* Originals[2] = {};
    if (!PatchSlots(&Vtable[SlotReset], 2, Replacements, Originals)) {
        Logf("could not patch the device vtable");
        return;
    }
    OriginalReset = reinterpret_cast<FResetFn>(Originals[0]);
    OriginalPresent = reinterpret_cast<FPresentFn>(Originals[1]);
    DeviceVtable = Vtable;
    Logf("Direct3D 9 device hooked");
}

HRESULT STDMETHODCALLTYPE HookedCreateDevice(IDirect3D9* D3d, UINT Adapter, D3DDEVTYPE Type, HWND Focus, DWORD Flags,
                                             D3DPRESENT_PARAMETERS* Params, IDirect3DDevice9** Out) {
    HRESULT Hr = OriginalCreateDevice(D3d, Adapter, Type, Focus, Flags, Params, Out);
    if (SUCCEEDED(Hr) && Out && *Out) HookDevice(*Out);
    return Hr;
}

IDirect3D9* WINAPI HookedDirect3DCreate9(UINT Sdk) {
    IDirect3D9* D3d = RealCreate ? RealCreate(Sdk) : nullptr;
    if (!D3d) return D3d;
    void** Vtable = *reinterpret_cast<void***>(D3d);
    if (Vtable != D3dVtable && !D3dVtable) {
        void* Replacement = reinterpret_cast<void*>(&HookedCreateDevice);
        void* Original = nullptr;
        if (PatchSlots(&Vtable[SlotCreateDevice], 1, &Replacement, &Original)) {
            OriginalCreateDevice = reinterpret_cast<FCreateDeviceFn>(Original);
            D3dVtable = Vtable;
        }
    }
    return D3d;
}

//Patching.

//WA resolves Direct3D by name at run time, and this is where we step in.
FARPROC WINAPI HookedGetProcAddress(HMODULE Module, LPCSTR Name) {
    FARPROC Found = NextGetProcAddress(Module, Name);
    if (!Found || HIWORD(reinterpret_cast<ULONG_PTR>(Name)) == 0) return Found;
    if (strcmp(Name, "Direct3DCreate9") == 0) {
        RealCreate = reinterpret_cast<FCreateFn>(Found);
        return reinterpret_cast<FARPROC>(&HookedDirect3DCreate9);
    }
    return Found;
}

//Points one of WA's imports at our function.
//The previous target is kept so other modules' hooks still run.
bool PatchImport(HMODULE Module, const char* Dll, const char* Function, void* Replacement, void** Previous) {
    BYTE* Base = reinterpret_cast<BYTE*>(Module);
    auto* Dos = reinterpret_cast<IMAGE_DOS_HEADER*>(Base);
    auto* Nt = reinterpret_cast<IMAGE_NT_HEADERS*>(Base + Dos->e_lfanew);
    IMAGE_DATA_DIRECTORY Dir = Nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!Dir.VirtualAddress) return false;
    for (auto* Imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(Base + Dir.VirtualAddress); Imp->Name; ++Imp) {
        if (_stricmp(reinterpret_cast<char*>(Base + Imp->Name), Dll) != 0 || !Imp->OriginalFirstThunk) continue;
        auto* Iat = reinterpret_cast<IMAGE_THUNK_DATA*>(Base + Imp->FirstThunk);
        auto* Names = reinterpret_cast<IMAGE_THUNK_DATA*>(Base + Imp->OriginalFirstThunk);
        for (int I = 0; Iat[I].u1.Function; ++I) {
            if (Names[I].u1.Ordinal & IMAGE_ORDINAL_FLAG) continue;
            auto* ByName = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(Base + Names[I].u1.AddressOfData);
            if (strcmp(reinterpret_cast<char*>(ByName->Name), Function) != 0) continue;
            return PatchSlots(reinterpret_cast<void**>(&Iat[I].u1.Function), 1, &Replacement, Previous);
        }
    }
    return false;
}

//Redirects the front end's "run a match" call through WkZoomRunGameHook.
bool PatchRunGame(void* Hook) {
    BYTE* Site = At<BYTE>(CallRunGame);
    LONG Rel = 0;
    __try {
        if (Site[0] != 0xE8) return false;
        memcpy(&Rel, Site + 1, sizeof(Rel));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    BYTE* Target = Site + 5 + Rel;
    if (Target != At<BYTE>(RunGame)) return false;
    DWORD Old = 0;
    if (!VirtualProtect(Site, 5, PAGE_EXECUTE_READWRITE, &Old)) return false;
    WkZoomRunGame = Target;
    LONG NewRel = static_cast<LONG>(reinterpret_cast<BYTE*>(Hook) - (Site + 5));
    memcpy(Site + 1, &NewRel, sizeof(NewRel));
    DWORD Ignored = 0;
    VirtualProtect(Site, 5, Old, &Ignored);
    FlushInstructionCache(GetCurrentProcess(), Site, 5);
    return true;
}
}

extern "C" void __cdecl WkZoomBeforeGame() { BeforeGame(); }
extern "C" void __cdecl WkZoomAfterGame() { AfterGame(); }

//Stands in for WA's run-a-match function: same stack arguments and registers, wrapped by our two calls.
extern "C" __declspec(naked) void WkZoomRunGameHook() {
    __asm {
        pushad
        call WkZoomBeforeGame
        popad
        pop dword ptr [WkZoomReturn]
        call dword ptr [WkZoomRunGame]
        push dword ptr [WkZoomReturn]
        pushad
        call WkZoomAfterGame
        popad
        ret
    }
}

namespace {
void Install() {
    GetModuleFileNameA(SelfModule, LogPath, MAX_PATH);
    if (char* Dot = strrchr(LogPath, '.')) strcpy_s(Dot, LogPath + MAX_PATH - Dot, ".log");
    DeleteFileA(LogPath);
    HMODULE Wa = GetModuleHandleA(nullptr);
    Delta = reinterpret_cast<DWORD>(Wa) - ImageBase;
    Logf("wkZoom loaded");
    if (ReadOption(OptionOff, 0) == 1) {
        Logf("switched off in settings.json");
        return;
    }
    if (!PatchRunGame(&WkZoomRunGameHook)) {
        Logf("this is not the WA 3.8.1 this module knows; nothing was changed");
        return;
    }
    struct FImport { const char* Dll; const char* Name; void* Hook; void** Previous; };
    const FImport Imports[] = {
        {"KERNEL32.dll", "GetProcAddress", &HookedGetProcAddress, reinterpret_cast<void**>(&NextGetProcAddress)},
        {"USER32.dll", "GetMessageA", &HookedGetMessageA, reinterpret_cast<void**>(&NextGetMessageA)},
        {"USER32.dll", "PeekMessageA", &HookedPeekMessageA, reinterpret_cast<void**>(&NextPeekMessageA)},
        {"USER32.dll", "SetWindowPos", &HookedSetWindowPos, reinterpret_cast<void**>(&NextSetWindowPos)},
    };
    for (const FImport& Import : Imports)
        if (!PatchImport(Wa, Import.Dll, Import.Name, Import.Hook, Import.Previous)) Logf("import not patched: %s", Import.Name);
    bSupported = true;
    Logf("hooks installed");
}
}

//Public interface.

WKZOOM_API int __cdecl wkZoom_Active() {
    return bSupported && bInMatch ? 1 : 0;
}

WKZOOM_API float __cdecl wkZoom_Get() {
    return GetTargetZoom();
}

WKZOOM_API void __cdecl wkZoom_Set(float Zoom) {
    SetTarget(Zoom);
}

WKZOOM_API void __cdecl wkZoom_Step(int Levels) {
    StepTarget(Levels);
}

WKZOOM_API void __cdecl wkZoom_Range(float* OutMin, float* OutMax) {
    if (OutMin) *OutMin = bInMatch ? GetMinZoom() : 1.0f;
    if (OutMax) *OutMax = bInMatch ? GetMaxZoom() : 1.0f;
}

WKZOOM_API void __cdecl wkZoom_ViewSize(int* OutW, int* OutH) {
    int W = bInMatch ? LogicalWFor(GetTargetZoom()) : 0;
    if (OutW) *OutW = W;
    if (OutH) *OutH = bInMatch ? LogicalHFor(W) : 0;
}

WKZOOM_API void __cdecl wkZoom_GetFrame(FWkZoomFrame* Out) {
    if (!Out) return;
    *Out = {};
    BYTE* Display = bSupported && bInMatch ? FindDisplay() : nullptr;
    if (!Display) return;
    Out->bActive = 1;
    Out->WindowW = RealW;
    Out->WindowH = RealH;
    Out->LogicalW = *reinterpret_cast<int*>(Display + DisplayW);
    Out->LogicalH = *reinterpret_cast<int*>(Display + DisplayH);
}

WKZOOM_API int __cdecl wkZoom_AddOverlay(FWkZoomOverlay Callback, void* User, int Order) {
    if (!Callback || OverlayCount >= MaxOverlays) return 0;
    int At = OverlayCount;
    while (At > 0 && Overlays[At - 1].Order > Order) {
        Overlays[At] = Overlays[At - 1];
        --At;
    }
    Overlays[At] = {Callback, User, Order};
    ++OverlayCount;
    return 1;
}

WKZOOM_API void __cdecl wkZoom_SetOverlay(FWkZoomOverlay Callback, void* User) {
    static bool bAdded = false;
    for (int I = 0; I < OverlayCount; ++I) {
        if (!bAdded || Overlays[I].Order != MainOverlayOrder) continue;
        Overlays[I].Callback = Callback;
        Overlays[I].User = User;
        return;
    }
    if (Callback) bAdded = wkZoom_AddOverlay(Callback, User, MainOverlayOrder) != 0;
}

BOOL WINAPI DllMain(HINSTANCE Instance, DWORD Reason, LPVOID) {
    if (Reason == DLL_PROCESS_ATTACH) {
        SelfModule = Instance;
        DisableThreadLibraryCalls(Instance);
        Install();
    }
    return TRUE;
}
