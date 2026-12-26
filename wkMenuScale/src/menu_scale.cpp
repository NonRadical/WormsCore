//wkMenuScale shows Worms Armageddon's 640x480 front end at the match window's size when the game runs windowed.
//WA keeps its own window and controls untouched at 640x480, hidden behind a larger window we own.
//The menu frame is stretched into that window without filtering, and mouse input is mapped back.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "../../common/settings.h"
#include <d3d9.h>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
const int BaseW = 640, BaseH = 480;
const char* const OptionsKey = "Software\\Team17SoftwareLTD\\WormsArmageddon\\Options";
//"menu": { "scale": n } in User\\settings.json: absent or 0 fills the window, 1 off, 2 whole-number factors only.
const char* const WindowClass = "wkMenuScaleWindow";
const DWORD FramedStyle = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPSIBLINGS;
const DWORD BorderlessStyle = WS_POPUP | WS_CLIPSIBLINGS;
const DWORD ScaledExStyle = WS_EX_NOACTIVATE;

HMODULE SelfModule = nullptr;
char LogPath[MAX_PATH] = "";

HWND RealWindow = nullptr; //WA's own window: 640x480 in the menus, the game's size in a match.
HWND ScaledWindow = nullptr; //Ours, shown over it in the menus at the game's size.
bool bActive = false;
HWND Tracked = nullptr; //Window WA asked a mouse-leave notification for.
RECT LastGameRect = {}; //Where WA last put its window for a match.
int LastGameW = 0, LastGameH = 0; //The client size it had there.
int PlacedW = 0, PlacedH = 0; //Match resolution our window was last sized for.
DWORD SettingsReadAt = 0;
int SettingMode = 0, GameW = 0, GameH = 0;
//WA keeps a changed resolution in memory and saves it later.
//What we last saw it use wins over the saved value until the saved value itself changes.
int SeenW = 0, SeenH = 0, SeenSavedW = 0, SeenSavedH = 0;
int SavedW = 0, SavedH = 0;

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

//Settings.

DWORD ReadDword(HKEY Key, const char* Name, DWORD Fallback) {
    DWORD Value = 0, Size = sizeof(Value), Type = 0;
    if (RegQueryValueExA(Key, Name, nullptr, &Type, reinterpret_cast<BYTE*>(&Value), &Size) == ERROR_SUCCESS && Type == REG_DWORD)
        return Value;
    return Fallback;
}

const int ResolutionBoxId = 1189; //The options screen's resolution box: a read-only edit showing "1920x1080".

//The resolution picked on the options screen, which WA only saves when that screen is left.
bool PendingResolution(int* W, int* H) {
    if (!RealWindow) return false;
    HWND Dialog = FindWindowExA(RealWindow, nullptr, "#32770", nullptr);
    HWND Box = Dialog ? GetDlgItem(Dialog, ResolutionBoxId) : nullptr;
    char Text[32] = "";
    if (!Box || SendMessageA(Box, WM_GETTEXT, sizeof(Text), reinterpret_cast<LPARAM>(Text)) <= 0) return false;
    //Digits, one separator character, digits, nothing else.
    int Values[2] = {0, 0}, Digits[2] = {0, 0}, Part = 0;
    for (const char* C = Text; *C; ++C) {
        if (*C >= '0' && *C <= '9') {
            Values[Part] = Values[Part] * 10 + (*C - '0');
            if (++Digits[Part] > 5) return false;
        } else if (Part == 0 && Digits[0] > 0) {
            Part = 1;
        } else {
            return false;
        }
    }
    if (Digits[0] < 3 || Digits[1] < 3) return false;
    *W = Values[0];
    *H = Values[1];
    return true;
}

//Our mode and WA's in-game resolution, re-read at most five times a second.
void ReadSettings() {
    DWORD Now = GetTickCount();
    if (SettingsReadAt && Now - SettingsReadAt < 200) return;
    SettingsReadAt = Now ? Now : 1;
    SettingMode = 0;
    GameW = GameH = 0;
    int Mode = WkSetting("menu", "scale", 0);
    SettingMode = Mode >= 0 && Mode <= 2 ? Mode : 0;
    //The match size is WA's own setting, which it keeps in the registry.
    HKEY Key = nullptr;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, OptionsKey, 0, KEY_QUERY_VALUE, &Key) == ERROR_SUCCESS) {
        GameW = static_cast<int>(ReadDword(Key, "DisplayXSize", 0));
        GameH = static_cast<int>(ReadDword(Key, "DisplayYSize", 0));
        RegCloseKey(Key);
    }
    SavedW = GameW;
    SavedH = GameH;
    int W = 0, H = 0;
    if (bActive && PendingResolution(&W, &H)) {
        SeenW = W;
        SeenH = H;
        SeenSavedW = SavedW;
        SeenSavedH = SavedH;
    }
    if (SeenW && SeenSavedW == SavedW && SeenSavedH == SavedH) {
        GameW = SeenW;
        GameH = SeenH;
    } else {
        SeenW = SeenH = 0;
    }
}

//Window position.
//Where the player left the window, kept between launches in User\settings.json beside WA.exe.
//Format: { "window": { "x": 957, "y": 514 } }, the top left corner of the picture in screen pixels.
//Other entries in the file are left as they are.

char SettingsPath[MAX_PATH] = "";
const char* const PositionKey = "\"window\"";
bool bHavePosition = false;
POINT WantedOrigin = {}; //Where the client area's top left corner goes.
bool bMatchOriginKnown = false; //False after WA placed its match window itself.
POINT MatchOrigin = {};

//Gives the start and end (past the closing brace) of the "window" entry in the file's text.
//Returns false if there is none.
bool FindPositionEntry(char* Text, char** Start, char** End) {
    char* Key = strstr(Text, PositionKey);
    char* Open = Key ? strchr(Key, '{') : nullptr;
    char* Close = Open ? strchr(Open, '}') : nullptr;
    if (!Close) return false;
    *Start = Key;
    *End = Close + 1;
    return true;
}

bool ReadNumber(const char* From, const char* To, const char* Name, long* Value) {
    const char* At = strstr(From, Name);
    const char* Colon = (At && At < To) ? strchr(At, ':') : nullptr;
    if (!Colon || Colon >= To) return false;
    char* Stop = nullptr;
    *Value = strtol(Colon + 1, &Stop, 10);
    return Stop != Colon + 1;
}

size_t ReadSettingsFile(char* Text, size_t Room) {
    FILE* F = nullptr;
    size_t Length = 0;
    if (fopen_s(&F, SettingsPath, "rb") == 0 && F) {
        Length = fread(Text, 1, Room - 1, F);
        fclose(F);
    }
    Text[Length] = 0;
    return Length;
}

void LoadPosition() {
    static char Text[0x10000];
    ReadSettingsFile(Text, sizeof(Text));
    char* Start = nullptr;
    char* End = nullptr;
    long X = 0, Y = 0;
    bHavePosition = FindPositionEntry(Text, &Start, &End) && ReadNumber(Start, End, "\"x\"", &X) && ReadNumber(Start, End, "\"y\"", &Y);
    if (bHavePosition) {
        WantedOrigin = {X, Y};
        Logf("window position (%ld,%ld) read from %s", X, Y, SettingsPath);
    }
}

void SavePosition(POINT Origin) {
    if (bHavePosition && Origin.x == WantedOrigin.x && Origin.y == WantedOrigin.y) return;
    WantedOrigin = Origin;
    bHavePosition = true;
    static char Text[0x10000];
    size_t Length = ReadSettingsFile(Text, sizeof(Text));
    char Entry[96];
    sprintf_s(Entry, "%s: { \"x\": %ld, \"y\": %ld }", PositionKey, Origin.x, Origin.y);
    FILE* F = nullptr;
    if (fopen_s(&F, SettingsPath, "wb") != 0 || !F) {
        Logf("could not write %s", SettingsPath);
        return;
    }
    char* Start = nullptr;
    char* End = nullptr;
    char* Last = strrchr(Text, '}');
    if (FindPositionEntry(Text, &Start, &End)) {
        fwrite(Text, 1, Start - Text, F);
        fputs(Entry, F);
        fwrite(End, 1, Text + Length - End, F);
    } else if (Last) {
        //Add it as the last entry of the object the file already holds.
        char* Before = Last;
        while (Before > Text && strchr(" \t\r\n", Before[-1])) --Before;
        fwrite(Text, 1, Before - Text, F);
        fprintf(F, "%s\n  %s\n", (Before > Text && Before[-1] != '{') ? "," : "", Entry);
        fwrite(Last, 1, Text + Length - Last, F);
    } else {
        fprintf(F, "{\n  %s\n}\n", Entry);
    }
    fclose(F);
    Logf("window position (%ld,%ld) saved", Origin.x, Origin.y);
}

//The saved place is used only while the middle of the title bar would be on a screen.
bool PositionUsable(int ClientW) {
    if (!bHavePosition) return false;
    POINT Grip = {WantedOrigin.x + ClientW / 2, WantedOrigin.y - 8};
    return MonitorFromPoint(Grip, MONITOR_DEFAULTTONULL) != nullptr;
}

//Coordinates.

POINT ClientOrigin(HWND Window) {
    POINT P = {0, 0};
    ClientToScreen(Window, &P);
    return P;
}

int FloorDiv(int A, int B) {
    int Q = A / B;
    if ((A % B != 0) && ((A < 0) != (B < 0))) --Q;
    return Q;
}

//Returns where the 640x480 picture sits inside our window: aspect kept, centred, black around it.
RECT PictureRect() {
    RECT C = {};
    GetClientRect(ScaledWindow, &C);
    int Cw = C.right > 0 ? C.right : BaseW, Ch = C.bottom > 0 ? C.bottom : BaseH;
    int W, H;
    if (SettingMode == 2) {
        int N = Cw / BaseW < Ch / BaseH ? Cw / BaseW : Ch / BaseH;
        if (N < 1) N = 1;
        W = BaseW * N;
        H = BaseH * N;
    } else if (Cw * BaseH <= Ch * BaseW) {
        W = Cw;
        H = Cw * BaseH / BaseW;
    } else {
        H = Ch;
        W = Ch * BaseW / BaseH;
    }
    int X = (Cw - W) / 2, Y = (Ch - H) / 2;
    RECT R = {X, Y, X + W, Y + H};
    return R;
}

//Maps a real screen position (over our window) to the position WA should believe (over its own).
POINT ToVirtual(POINT P) {
    POINT S = ClientOrigin(ScaledWindow), R = ClientOrigin(RealWindow);
    RECT Pic = PictureRect();
    return {R.x + FloorDiv((P.x - S.x - Pic.left) * BaseW, Pic.right - Pic.left),
            R.y + FloorDiv((P.y - S.y - Pic.top) * BaseH, Pic.bottom - Pic.top)};
}

POINT ToReal(POINT V) {
    POINT S = ClientOrigin(ScaledWindow), R = ClientOrigin(RealWindow);
    RECT Pic = PictureRect();
    return {S.x + Pic.left + (V.x - R.x) * (Pic.right - Pic.left) / BaseW,
            S.y + Pic.top + (V.y - R.y) * (Pic.bottom - Pic.top) / BaseH};
}

bool InRealTree(HWND Window) {
    return Window && (Window == RealWindow || IsChild(RealWindow, Window));
}

//Returns the window of WA's that a point belongs to, as Windows would pick it: topmost first, skipping transparent ones.
HWND Descend(HWND Parent, POINT V, bool bForMouse) {
    for (HWND Child = GetWindow(Parent, GW_CHILD); Child; Child = GetWindow(Child, GW_HWNDNEXT)) {
        if (!IsWindowVisible(Child)) continue;
        if (bForMouse && !IsWindowEnabled(Child)) continue;
        RECT R;
        if (!GetWindowRect(Child, &R) || !PtInRect(&R, V)) continue;
        if (SendMessageA(Child, WM_NCHITTEST, 0, MAKELPARAM(V.x, V.y)) == HTTRANSPARENT) continue;
        return Descend(Child, V, bForMouse);
    }
    return Parent;
}

//Returns null when the point is outside WA's 640x480 client area (the black bars, or off the window).
HWND WindowAt(POINT V, bool bForMouse) {
    POINT O = ClientOrigin(RealWindow);
    if (V.x < O.x || V.y < O.y || V.x >= O.x + BaseW || V.y >= O.y + BaseH) return nullptr;
    return Descend(RealWindow, V, bForMouse);
}

//Placement.

RECT MonitorRect(HWND Window) {
    MONITORINFO Info = {sizeof(Info)};
    if (GetMonitorInfoA(MonitorFromWindow(Window, MONITOR_DEFAULTTONEAREST), &Info)) return Info.rcMonitor;
    RECT R = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    return R;
}

LRESULT CALLBACK ScaledProc(HWND Window, UINT Message, WPARAM WParam, LPARAM LParam);

bool EnsureScaledWindow(HWND Owner) {
    if (ScaledWindow && GetWindow(ScaledWindow, GW_OWNER) != Owner) {
        DestroyWindow(ScaledWindow);
        ScaledWindow = nullptr;
    }
    if (ScaledWindow) return true;
    WNDCLASSEXA Wc = {sizeof(Wc)};
    Wc.style = CS_DBLCLKS;
    Wc.lpfnWndProc = ScaledProc;
    Wc.hInstance = SelfModule;
    Wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    Wc.hIcon = reinterpret_cast<HICON>(GetClassLongPtrA(Owner, GCLP_HICON));
    Wc.hIconSm = reinterpret_cast<HICON>(GetClassLongPtrA(Owner, GCLP_HICONSM));
    Wc.lpszClassName = WindowClass;
    RegisterClassExA(&Wc); //Fails harmlessly when already registered.
    char Title[128] = "Worms Armageddon";
    GetWindowTextA(Owner, Title, sizeof(Title));
    ScaledWindow = CreateWindowExA(ScaledExStyle, WindowClass, Title, FramedStyle,
                                    0, 0, 100, 100, Owner, nullptr, SelfModule, nullptr);
    if (!ScaledWindow) Logf("CreateWindowEx failed: %lu", GetLastError());
    return ScaledWindow != nullptr;
}

//Puts our window where the match window is (or will be): same size, same place.
void Place() {
    RECT Mon = MonitorRect(RealWindow);
    int Mw = Mon.right - Mon.left, Mh = Mon.bottom - Mon.top;
    int Cw = GameW >= BaseW ? GameW : BaseW, Ch = GameH >= BaseH ? GameH : BaseH;
    DWORD Style = FramedStyle;
    RECT Outer;
    if (LastGameW == Cw && LastGameH == Ch) {
        //WA's own match window: reuse its exact rectangle and frame.
        Outer = LastGameRect;
        Style = (GetWindowLongA(RealWindow, GWL_STYLE) & WS_CAPTION) == WS_CAPTION && (Outer.right - Outer.left) > Cw
                    ? FramedStyle : BorderlessStyle;
    } else if (Cw >= Mw && Ch >= Mh) {
        Style = BorderlessStyle;
        Outer = Mon;
    } else {
        //WA centres the client area of its match window on the screen.
        RECT R = {0, 0, Cw, Ch};
        AdjustWindowRectEx(&R, Style, FALSE, ScaledExStyle);
        int X = Mon.left + (Mw - Cw) / 2 + R.left, Y = Mon.top + (Mh - Ch) / 2 + R.top;
        Outer = {X, Y, X + (R.right - R.left), Y + (R.bottom - R.top)};
    }
    if (Style == FramedStyle && PositionUsable(Cw)) {
        RECT Frame = {0, 0, 0, 0};
        AdjustWindowRectEx(&Frame, Style, FALSE, ScaledExStyle);
        OffsetRect(&Outer, WantedOrigin.x + Frame.left - Outer.left, WantedOrigin.y + Frame.top - Outer.top);
    }
    SetWindowLongA(ScaledWindow, GWL_STYLE, static_cast<LONG>(Style));
    SetWindowPos(ScaledWindow, HWND_TOP, Outer.left, Outer.top, Outer.right - Outer.left, Outer.bottom - Outer.top,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_FRAMECHANGED);
    PlacedW = GameW;
    PlacedH = GameH;
    RECT Pic = PictureRect();
    Logf("menu window %ldx%ld at (%ld,%ld), picture %ldx%ld", Outer.right - Outer.left, Outer.bottom - Outer.top,
         Outer.left, Outer.top, Pic.right - Pic.left, Pic.bottom - Pic.top);
}

void Activate() {
    if (!EnsureScaledWindow(RealWindow)) return;
    ReadSettings();
    Place();
    Tracked = nullptr;
    bActive = true;
}

void Deactivate(const char* Why) {
    if (!bActive) return;
    bActive = false;
    Tracked = nullptr;
    if (ScaledWindow) ShowWindow(ScaledWindow, SW_HIDE);
    Logf("menu scaling off: %s", Why);
}

//Keeps WA's window directly under ours so it never shows.
void AlignRealWindow() {
    POINT S = ClientOrigin(ScaledWindow), R = ClientOrigin(RealWindow);
    RECT Pic = PictureRect(), W = {};
    int Dx = S.x + Pic.left - R.x, Dy = S.y + Pic.top - R.y;
    if ((Dx || Dy) && GetWindowRect(RealWindow, &W))
        SetWindowPos(RealWindow, nullptr, W.left + Dx, W.top + Dy, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

bool bUpdating = false;

//Decides whether our window should be covering WA's.
//Runs from the message pump, window moves and presents.
void Update() {
    if (bUpdating || !RealWindow) return;
    if (!IsWindow(RealWindow)) {
        RealWindow = nullptr;
        Deactivate("WA's window is gone");
        return;
    }
    if (GetWindowThreadProcessId(RealWindow, nullptr) != GetCurrentThreadId()) return;
    if (IsIconic(RealWindow) || !IsWindowVisible(RealWindow)) return;
    bUpdating = true;
    ReadSettings();
    RECT Client = {};
    GetClientRect(RealWindow, &Client);
    bool bFramed = (GetWindowLongA(RealWindow, GWL_STYLE) & WS_CAPTION) == WS_CAPTION;
    bool bMenuSized = Client.right == BaseW && Client.bottom == BaseH;
    if (!bMenuSized) {
        //A match: remember where WA put its window so the menu can come back in the same place.
        if (GetWindowRect(RealWindow, &LastGameRect)) {
            LastGameW = Client.right;
            LastGameH = Client.bottom;
            if (bFramed) {
                //WA's hooked calls put it where we wanted.
                //Anywhere else means the player dragged it.
                POINT Origin = ClientOrigin(RealWindow);
                if (!bMatchOriginKnown) {
                    MatchOrigin = Origin;
                    bMatchOriginKnown = true;
                } else if ((Origin.x != MatchOrigin.x || Origin.y != MatchOrigin.y) && GetAsyncKeyState(VK_LBUTTON) >= 0) {
                    MatchOrigin = Origin;
                    SavePosition(Origin);
                }
                SeenW = Client.right;
                SeenH = Client.bottom;
                SeenSavedW = SavedW;
                SeenSavedH = SavedH;
            }
        }
    }
    bool bWant = SettingMode != 1 && bFramed && bMenuSized;
    if (bWant && !bActive) {
        Activate();
        if (bActive) Logf("menu scaling on");
    }
    else if (!bWant && bActive) Deactivate(bMenuSized ? "switched off or full screen" : "match window");
    //The match resolution was changed in the options: follow it at once.
    if (bActive && (GameW != PlacedW || GameH != PlacedH)) Place();
    if (bActive) {
        AlignRealWindow();
        //Ours must never be the active or a disabled window: WA would take it for its dialogs' parent.
        if (GetActiveWindow() == ScaledWindow) SetActiveWindow(RealWindow);
        if (!IsWindowEnabled(ScaledWindow)) EnableWindow(ScaledWindow, TRUE);
    }
    bUpdating = false;
}

//WA's main window is the framed Afx one.
//It is found from the first message it pumps.
void FindRealWindow(HWND From) {
    if (RealWindow || !From) return;
    HWND Root = GetAncestor(From, GA_ROOT);
    char Name[64] = "";
    if (!Root || !GetClassNameA(Root, Name, sizeof(Name)) || strncmp(Name, "Afx:", 4) != 0) return;
    if ((GetWindowLongA(Root, GWL_STYLE) & WS_CAPTION) != WS_CAPTION || !IsWindowVisible(Root)) return;
    RealWindow = Root;
}

//Called once per presented frame.
//Returns the window to present into, or null for WA's own present.
HWND FrameTarget(HWND DeviceWindow, UINT Width, UINT Height, BOOL bWindowed) {
    HWND Root = GetAncestor(DeviceWindow, GA_ROOT);
    if (Root && Root != RealWindow && GetWindowThreadProcessId(Root, nullptr) == GetCurrentThreadId()) {
        Deactivate("presenting to another window");
        RealWindow = Root;
    }
    Update();
    if (!bActive || !bWindowed || Width != BaseW || Height != BaseH) return nullptr;
    return ScaledWindow;
}

//Input.

void LeaveTracked() {
    if (Tracked) {
        if (IsWindow(Tracked)) PostMessageA(Tracked, WM_MOUSELEAVE, 0, 0);
        Tracked = nullptr;
    }
}

POINT LparamPoint(LPARAM LParam) {
    return {static_cast<short>(LOWORD(LParam)), static_cast<short>(HIWORD(LParam))};
}

//Turns a mouse message Windows addressed by real position into the one WA would have got at 1x.
void Rewrite(MSG* Msg) {
    if (!bActive || !Msg) return;
    if (Msg->hwnd == ScaledWindow && Msg->message == WM_MOUSELEAVE) {
        LeaveTracked();
        return;
    }
    if (Msg->message < WM_MOUSEFIRST || Msg->message > WM_MOUSELAST) return;
    bool bWheel = Msg->message == WM_MOUSEWHEEL || Msg->message == WM_MOUSEHWHEEL;
    bool bOurs = Msg->hwnd == ScaledWindow;
    if (!bOurs && !InRealTree(Msg->hwnd)) return;

    POINT Real = LparamPoint(Msg->lParam);
    if (!bWheel) ClientToScreen(Msg->hwnd, &Real);
    POINT V = ToVirtual(Real);
    HWND Target = Msg->hwnd;
    if (bOurs) {
        Target = WindowAt(V, true);
        if (!Target) {
            //Over the black bars: nothing of WA's is there.
            LeaveTracked();
            Msg->message = WM_NULL;
            return;
        }
        //A class without CS_DBLCLKS gets a second button-down, not a double-click.
        bool bDbl = Msg->message == WM_LBUTTONDBLCLK || Msg->message == WM_RBUTTONDBLCLK || Msg->message == WM_MBUTTONDBLCLK;
        if (bDbl && !(GetClassLongPtrA(Target, GCL_STYLE) & CS_DBLCLKS)) Msg->message -= 2;
        if (Tracked && Tracked != Target) LeaveTracked();
        TRACKMOUSEEVENT Tme = {sizeof(Tme), TME_LEAVE, ScaledWindow, 0};
        TrackMouseEvent(&Tme);
        Msg->hwnd = Target;
    }
    POINT Local = V;
    if (!bWheel) ScreenToClient(Target, &Local);
    Msg->lParam = MAKELPARAM(Local.x, Local.y);
    Msg->pt = V;
}

void Pumped(MSG* Msg) {
    FindRealWindow(Msg->hwnd);
    Update();
    Rewrite(Msg);
}

BOOL WINAPI HookedGetMessageA(LPMSG Msg, HWND Window, UINT FilterMin, UINT FilterMax) {
    BOOL R = GetMessageA(Msg, Window, FilterMin, FilterMax);
    if (R > 0 && Msg) Pumped(Msg);
    return R;
}

BOOL WINAPI HookedPeekMessageA(LPMSG Msg, HWND Window, UINT FilterMin, UINT FilterMax, UINT Remove) {
    BOOL R = PeekMessageA(Msg, Window, FilterMin, FilterMax, Remove);
    if (R && Msg) Pumped(Msg);
    return R;
}

//WA is about to shrink its match window to the menu's size: cover it first, so the small window never shows.
void BeforeResize(HWND Window, int W, int H) {
    if (Window != RealWindow || bActive || bUpdating || !RealWindow) return;
    if (GetWindowThreadProcessId(RealWindow, nullptr) != GetCurrentThreadId()) return;
    LONG Style = GetWindowLongA(RealWindow, GWL_STYLE);
    if ((Style & WS_CAPTION) != WS_CAPTION || IsIconic(RealWindow) || !IsWindowVisible(RealWindow)) return;
    RECT Menu = {0, 0, BaseW, BaseH};
    AdjustWindowRectEx(&Menu, static_cast<DWORD>(Style), FALSE, static_cast<DWORD>(GetWindowLongA(RealWindow, GWL_EXSTYLE)));
    if (W != Menu.right - Menu.left || H != Menu.bottom - Menu.top) return;
    ReadSettings();
    if (SettingMode == 1) return;
    RECT Client = {};
    if (GetClientRect(RealWindow, &Client) && (Client.right != BaseW || Client.bottom != BaseH)
        && GetWindowRect(RealWindow, &LastGameRect)) {
        LastGameW = Client.right;
        LastGameH = Client.bottom;
    }
    bUpdating = true;
    Activate();
    bUpdating = false;
}

//WA centres its window whenever it places it: put it where the player left it instead.
void KeepPosition(HWND Window, int* X, int* Y, int W, int H) {
    if (Window != RealWindow || !RealWindow) return;
    bMatchOriginKnown = false;
    DWORD Style = static_cast<DWORD>(GetWindowLongA(Window, GWL_STYLE));
    if ((Style & WS_CAPTION) != WS_CAPTION) return;
    RECT Frame = {0, 0, 0, 0};
    AdjustWindowRectEx(&Frame, Style, FALSE, static_cast<DWORD>(GetWindowLongA(Window, GWL_EXSTYLE)));
    int ClientW = W - (Frame.right - Frame.left), ClientH = H - (Frame.bottom - Frame.top);
    RECT Mon = MonitorRect(Window);
    if (ClientW >= Mon.right - Mon.left && ClientH >= Mon.bottom - Mon.top) return;
    if (!PositionUsable(ClientW)) return;
    *X = WantedOrigin.x + Frame.left;
    *Y = WantedOrigin.y + Frame.top;
}

//WA resizes its window between menu and match.
//This covers or uncovers it in the same step.
BOOL WINAPI HookedSetWindowPos(HWND Window, HWND After, int X, int Y, int W, int H, UINT Flags) {
    if (!(Flags & SWP_NOSIZE)) BeforeResize(Window, W, H);
    if (!(Flags & SWP_NOMOVE)) {
        RECT Now = {};
        if ((Flags & SWP_NOSIZE) && GetWindowRect(Window, &Now)) {
            W = Now.right - Now.left;
            H = Now.bottom - Now.top;
        }
        KeepPosition(Window, &X, &Y, W, H);
    }
    BOOL R = SetWindowPos(Window, After, X, Y, W, H, Flags);
    if (Window == RealWindow) Update();
    return R;
}

BOOL WINAPI HookedMoveWindow(HWND Window, int X, int Y, int W, int H, BOOL bRepaint) {
    BeforeResize(Window, W, H);
    KeepPosition(Window, &X, &Y, W, H);
    BOOL R = MoveWindow(Window, X, Y, W, H, bRepaint);
    if (Window == RealWindow) Update();
    return R;
}

BOOL WINAPI HookedSetWindowPlacement(HWND Window, const WINDOWPLACEMENT* Placement) {
    if (Placement)
        BeforeResize(Window, Placement->rcNormalPosition.right - Placement->rcNormalPosition.left,
                      Placement->rcNormalPosition.bottom - Placement->rcNormalPosition.top);
    WINDOWPLACEMENT Moved = {};
    if (Placement) {
        Moved = *Placement;
        RECT& Rect = Moved.rcNormalPosition;
        int X = Rect.left, Y = Rect.top;
        KeepPosition(Window, &X, &Y, Rect.right - Rect.left, Rect.bottom - Rect.top);
        OffsetRect(&Rect, X - Rect.left, Y - Rect.top);
        Placement = &Moved;
    }
    BOOL R = SetWindowPlacement(Window, Placement);
    if (Window == RealWindow) Update();
    return R;
}

//WA holds the mouse whether or not its window is in front: a match started behind another window took the mouse while the keys went elsewhere.
bool InFront() {
    DWORD Process = 0;
    HWND Front = GetForegroundWindow();
    return Front && GetWindowThreadProcessId(Front, &Process) && Process == GetCurrentProcessId();
}

bool bClipWaiting = false; //A clip asked for while another program was in front, set once the game is in front again.
RECT ClipWaiting = {};

void ClipWhenInFront() {
    if (!bClipWaiting || !InFront()) return;
    bClipWaiting = false;
    ClipCursor(&ClipWaiting);
}

BOOL WINAPI HookedGetCursorPos(LPPOINT Point) {
    ClipWhenInFront();
    BOOL R = GetCursorPos(Point);
    if (R && bActive && Point) *Point = ToVirtual(*Point);
    return R;
}

DWORD WINAPI HookedGetMessagePos() {
    DWORD D = GetMessagePos();
    if (!bActive) return D;
    POINT V = ToVirtual(LparamPoint(static_cast<LPARAM>(D)));
    return static_cast<DWORD>(MAKELONG(V.x, V.y));
}

BOOL WINAPI HookedSetCursorPos(int X, int Y) {
    if (!InFront()) return TRUE;
    ClipWhenInFront();
    if (bActive) {
        POINT P = ToReal({X, Y});
        return SetCursorPos(P.x, P.y);
    }
    return SetCursorPos(X, Y);
}

BOOL WINAPI HookedClipCursor(const RECT* Rect) {
    RECT Mapped = Rect ? *Rect : RECT{};
    if (bActive && Rect) {
        POINT A = ToReal({Rect->left, Rect->top}), B = ToReal({Rect->right, Rect->bottom});
        Mapped = {A.x, A.y, B.x, B.y};
    }
    bClipWaiting = Rect && !InFront();
    if (bClipWaiting) {
        ClipWaiting = Mapped;
        return TRUE;
    }
    return ClipCursor(Rect ? &Mapped : nullptr);
}

HWND WINAPI HookedWindowFromPoint(POINT Point) {
    if (!bActive) return WindowFromPoint(Point);
    if (HWND Inside = WindowAt(Point, false)) return Inside;
    RECT Whole;
    if (GetWindowRect(RealWindow, &Whole) && PtInRect(&Whole, Point)) return RealWindow;
    HWND Found = WindowFromPoint(ToReal(Point));
    return Found == ScaledWindow ? RealWindow : Found;
}

//WA picks the parent of each menu screen from these.
//It must only ever see its own window.
HWND OwnWindow(HWND Window) {
    return (Window && Window == ScaledWindow && RealWindow) ? RealWindow : Window;
}

HWND WINAPI HookedGetLastActivePopup(HWND Window) {
    return OwnWindow(GetLastActivePopup(Window));
}

HWND WINAPI HookedGetActiveWindow() {
    return OwnWindow(GetActiveWindow());
}

HWND WINAPI HookedGetForegroundWindow() {
    return OwnWindow(GetForegroundWindow());
}

typedef BOOL (WINAPI* FTrackFn)(LPTRACKMOUSEEVENT);
FTrackFn RealTrack = nullptr;

//Windows would report an instant leave, as the real cursor is never over WA's own controls.
BOOL WINAPI HookedTrackMouseEvent(LPTRACKMOUSEEVENT Event) {
    if (bActive && Event && InRealTree(Event->hwndTrack)) {
        if (Event->dwFlags & TME_QUERY) return TRUE;
        if (Event->dwFlags & TME_CANCEL) {
            if (Tracked == Event->hwndTrack) Tracked = nullptr;
        } else if (Event->dwFlags & TME_LEAVE) {
            Tracked = Event->hwndTrack;
        }
        return TRUE;
    }
    return (RealTrack ? RealTrack : TrackMouseEvent)(Event);
}

LRESULT CALLBACK ScaledProc(HWND Window, UINT Message, WPARAM WParam, LPARAM LParam) {
    switch (Message) {
    case WM_SETCURSOR:
        if (bActive && LOWORD(LParam) == HTCLIENT) {
            POINT P;
            GetCursorPos(&P);
            HWND Target = WindowAt(ToVirtual(P), true);
            if (!Target) break;
            SendMessageA(Target, WM_SETCURSOR, reinterpret_cast<WPARAM>(Target), LParam);
            return TRUE;
        }
        break;
    case WM_MOUSEACTIVATE:
        //Keyboard focus stays with WA's own window.
        //Ours only shows the picture.
        if (RealWindow && GetForegroundWindow() != RealWindow) SetForegroundWindow(RealWindow);
        return MA_NOACTIVATE;
    case WM_EXITSIZEMOVE:
        //The player dropped the menu window somewhere: that is where the game's window lives from now on.
        if (bActive && (GetWindowLongA(Window, GWL_STYLE) & WS_CAPTION) == WS_CAPTION) SavePosition(ClientOrigin(Window));
        break;
    case WM_CLOSE:
        if (RealWindow) PostMessageA(RealWindow, WM_SYSCOMMAND, SC_CLOSE, 0);
        return 0;
    case WM_SYSCOMMAND:
        if ((WParam & 0xFFF0) == SC_MINIMIZE && RealWindow) {
            ShowWindow(RealWindow, SW_MINIMIZE);
            return 0;
        }
        break;
    case WM_ACTIVATE:
        //Dragging the title bar can activate us despite WS_EX_NOACTIVATE: hand it straight back.
        if (LOWORD(WParam) != WA_INACTIVE && RealWindow) PostMessageA(Window, WM_APP, 0, 0);
        break;
    case WM_APP:
        if (RealWindow && GetActiveWindow() == Window) SetActiveWindow(RealWindow);
        return 0;
    case WM_ENABLE:
        if (!WParam) PostMessageA(Window, WM_APP + 1, 0, 0);
        break;
    case WM_APP + 1:
        EnableWindow(Window, TRUE);
        return 0;
    case WM_ERASEBKGND: {
        //Black until the first frame arrives, and behind the bars.
        RECT Rc;
        GetClientRect(Window, &Rc);
        FillRect(reinterpret_cast<HDC>(WParam), &Rc, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        return 1;
    }
    case WM_PAINT:
        ValidateRect(Window, nullptr);
        return 0;
    case WM_DESTROY:
        if (Window == ScaledWindow) {
            ScaledWindow = nullptr;
            bActive = false;
        }
        break;
    }
    return DefWindowProcA(Window, Message, WParam, LParam);
}

//Direct3D 9.

typedef HRESULT (STDMETHODCALLTYPE* FPresentFn)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
typedef HRESULT (STDMETHODCALLTYPE* FResetFn)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
typedef HRESULT (STDMETHODCALLTYPE* FCreateDeviceFn)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
typedef IDirect3D9* (WINAPI* FCreateFn)(UINT);
const int SlotCreateDevice = 16, SlotReset = 16, SlotPresent = 17;

void** DeviceVtable = nullptr;
void** D3dVtable = nullptr;
FPresentFn OriginalPresent = nullptr;
FResetFn OriginalReset = nullptr;
FCreateDeviceFn OriginalCreateDevice = nullptr;
FCreateFn RealCreate = nullptr;
IDirect3DSwapChain9* Chain = nullptr;
HWND ChainWindow = nullptr;
UINT ChainW = 0, ChainH = 0;
bool bReportedFailure = false, bReportedSuccess = false;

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

//Copies WA's back buffer into a swap chain the size of our window, unfiltered, and presents that.
HRESULT PresentScaled(IDirect3DDevice9* Device, HWND Window, UINT Interval) {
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
    RECT Pic = PictureRect();
    if (SUCCEEDED(Hr)) Device->ColorFill(Dest, nullptr, D3DCOLOR_XRGB(0, 0, 0));
    if (SUCCEEDED(Hr)) Hr = Device->StretchRect(Source, nullptr, Dest, &Pic, D3DTEXF_POINT);
    SafeRelease(Source);
    SafeRelease(Dest);
    if (FAILED(Hr)) {
        ReportFailure("StretchRect", Hr);
        return Hr;
    }
    Hr = Chain->Present(nullptr, nullptr, nullptr, nullptr, 0);
    if (SUCCEEDED(Hr) && !bReportedSuccess) {
        bReportedSuccess = true;
        Logf("presenting %ux%u into the scaled window", W, H);
    }
    return Hr;
}

HRESULT STDMETHODCALLTYPE HookedPresent(IDirect3DDevice9* Device, const RECT* Src, const RECT* Dst, HWND Window, const RGNDATA* Dirty) {
    if (!Src && !Dst && !Window) {
        IDirect3DSwapChain9* Implicit = nullptr;
        D3DPRESENT_PARAMETERS Params = {};
        HWND Target = nullptr;
        if (SUCCEEDED(Device->GetSwapChain(0, &Implicit)) && Implicit) {
            if (SUCCEEDED(Implicit->GetPresentParameters(&Params)))
                Target = FrameTarget(Params.hDeviceWindow, Params.BackBufferWidth, Params.BackBufferHeight, Params.Windowed);
            Implicit->Release();
        }
        if (Target) {
            HRESULT Hr = PresentScaled(Device, Target, Params.PresentationInterval);
            //Device loss goes back to WA, which resets.
            //Any other failure falls back to its own present.
            if (SUCCEEDED(Hr) || Hr == D3DERR_DEVICELOST || Hr == D3DERR_DEVICENOTRESET) return Hr;
            DropChain();
            Deactivate("scaled present failed");
        } else if (Chain) {
            DropChain();
        }
    }
    return OriginalPresent(Device, Src, Dst, Window, Dirty);
}

//An additional swap chain left alive makes Reset fail, so it goes first.
HRESULT STDMETHODCALLTYPE HookedReset(IDirect3DDevice9* Device, D3DPRESENT_PARAMETERS* Params) {
    DropChain();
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
            Logf("Direct3DCreate9 seen; CreateDevice hooked");
        }
    }
    return D3d;
}

//Import patching.

//WA resolves Direct3D and TrackMouseEvent by name at run time, and this is where we step in.
FARPROC WINAPI HookedGetProcAddress(HMODULE Module, LPCSTR Name) {
    FARPROC Found = GetProcAddress(Module, Name);
    if (!Found || HIWORD(reinterpret_cast<ULONG_PTR>(Name)) == 0) return Found;
    if (strcmp(Name, "Direct3DCreate9") == 0) {
        RealCreate = reinterpret_cast<FCreateFn>(Found);
        return reinterpret_cast<FARPROC>(&HookedDirect3DCreate9);
    }
    if (strcmp(Name, "TrackMouseEvent") == 0 || strcmp(Name, "_TrackMouseEvent") == 0) {
        RealTrack = reinterpret_cast<FTrackFn>(Found);
        return reinterpret_cast<FARPROC>(&HookedTrackMouseEvent);
    }
    return Found;
}

bool PatchImport(HMODULE Module, const char* Dll, const char* Function, void* Replacement) {
    BYTE* Base = reinterpret_cast<BYTE*>(Module);
    auto* Dos = reinterpret_cast<IMAGE_DOS_HEADER*>(Base);
    auto* Nt = reinterpret_cast<IMAGE_NT_HEADERS*>(Base + Dos->e_lfanew);
    IMAGE_DATA_DIRECTORY Dir = Nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!Dir.VirtualAddress) return false;
    HMODULE Source = GetModuleHandleA(Dll);
    void* ByAddress = Source ? reinterpret_cast<void*>(GetProcAddress(Source, Function)) : nullptr;
    for (auto* Imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(Base + Dir.VirtualAddress); Imp->Name; ++Imp) {
        if (_stricmp(reinterpret_cast<char*>(Base + Imp->Name), Dll) != 0) continue;
        auto* Iat = reinterpret_cast<IMAGE_THUNK_DATA*>(Base + Imp->FirstThunk);
        auto* Names = Imp->OriginalFirstThunk ? reinterpret_cast<IMAGE_THUNK_DATA*>(Base + Imp->OriginalFirstThunk) : nullptr;
        for (int I = 0; Iat[I].u1.Function; ++I) {
            bool bMatch;
            if (Names && !(Names[I].u1.Ordinal & IMAGE_ORDINAL_FLAG)) {
                auto* ByName = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(Base + Names[I].u1.AddressOfData);
                bMatch = strcmp(reinterpret_cast<char*>(ByName->Name), Function) == 0;
            } else {
                bMatch = ByAddress && reinterpret_cast<void*>(Iat[I].u1.Function) == ByAddress;
            }
            if (!bMatch) continue;
            void* Original = nullptr;
            return PatchSlots(reinterpret_cast<void**>(&Iat[I].u1.Function), 1, &Replacement, &Original);
        }
    }
    return false;
}

void Install() {
    GetModuleFileNameA(SelfModule, LogPath, MAX_PATH);
    if (char* Dot = strrchr(LogPath, '.')) strcpy_s(Dot, LogPath + MAX_PATH - Dot, ".log");
    DeleteFileA(LogPath);
    Logf("wkMenuScale loaded");
    GetModuleFileNameA(nullptr, SettingsPath, MAX_PATH);
    if (char* Slash = strrchr(SettingsPath, '\\')) strcpy_s(Slash + 1, SettingsPath + MAX_PATH - Slash - 1, "User\\settings.json");
    LoadPosition();
    HMODULE Wa = GetModuleHandleA(nullptr);
    struct FImport { const char* Dll; const char* Name; void* Hook; };
    const FImport Imports[] = {
        {"KERNEL32.dll", "GetProcAddress", &HookedGetProcAddress},
        {"USER32.dll", "GetMessageA", &HookedGetMessageA},
        {"USER32.dll", "PeekMessageA", &HookedPeekMessageA},
        {"USER32.dll", "GetCursorPos", &HookedGetCursorPos},
        {"USER32.dll", "GetMessagePos", &HookedGetMessagePos},
        {"USER32.dll", "SetCursorPos", &HookedSetCursorPos},
        {"USER32.dll", "ClipCursor", &HookedClipCursor},
        {"USER32.dll", "WindowFromPoint", &HookedWindowFromPoint},
        {"USER32.dll", "SetWindowPos", &HookedSetWindowPos},
        {"USER32.dll", "MoveWindow", &HookedMoveWindow},
        {"USER32.dll", "SetWindowPlacement", &HookedSetWindowPlacement},
        {"USER32.dll", "GetLastActivePopup", &HookedGetLastActivePopup},
        {"USER32.dll", "GetActiveWindow", &HookedGetActiveWindow},
        {"USER32.dll", "GetForegroundWindow", &HookedGetForegroundWindow},
    };
    for (const FImport& Import : Imports)
        if (!PatchImport(Wa, Import.Dll, Import.Name, Import.Hook)) Logf("import not patched: %s", Import.Name);
    ReadSettings();
    Logf("imports patched; menu scale setting = %d, match resolution %dx%d", SettingMode, GameW, GameH);
}
}

BOOL WINAPI DllMain(HINSTANCE Instance, DWORD Reason, LPVOID) {
    if (Reason == DLL_PROCESS_ATTACH) {
        SelfModule = Instance;
        DisableThreadLibraryCalls(Instance);
        Install();
    }
    return TRUE;
}
