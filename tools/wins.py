# wins.py: lists the game's top-level windows and their child controls (id, class, rectangle, text).
import os, ctypes, sys
from ctypes import wintypes
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mem
u = ctypes.WinDLL("user32")
PROC = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
def info(h):
    cls = ctypes.create_string_buffer(64); u.GetClassNameA(h, cls, 64)
    txt = ctypes.create_string_buffer(80); u.GetWindowTextA(h, txt, 80)
    r = wintypes.RECT(); u.GetWindowRect(h, ctypes.byref(r))
    return "%08x id %5d vis %d %-22s (%d,%d %dx%d) %r" % (h, u.GetDlgCtrlID(h), u.IsWindowVisible(h), cls.value.decode(), r.left, r.top, r.right - r.left, r.bottom - r.top, txt.value.decode("latin1"))
def top(h, l):
    pid = wintypes.DWORD(); u.GetWindowThreadProcessId(h, ctypes.byref(pid))
    if pid.value == mem.PID and (u.IsWindowVisible(h) or len(sys.argv) > 1):
        print(info(h))
        def child(c, l2):
            if u.IsWindowVisible(c): print("   ", "  " if u.GetParent(c) != h else "", info(c))
            return True
        u.EnumChildWindows(h, PROC(child), 0)
    return True
u.EnumWindows(PROC(top), 0)
