# cmd.py <control id>: presses a button of the game's front end by posting its WM_COMMAND to the visible dialog.
import os, ctypes, sys
from ctypes import wintypes
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mem
u = ctypes.WinDLL("user32")
PROC = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
want = int(sys.argv[1]); done = []
def child(c, l):
    if not done and u.GetDlgCtrlID(c) == want and u.IsWindowVisible(c):
        u.PostMessageA(u.GetParent(c), 0x111, want, c); done.append(c)
    return True
def top(h, l):
    pid = wintypes.DWORD(); u.GetWindowThreadProcessId(h, ctypes.byref(pid))
    if pid.value == mem.PID: u.EnumChildWindows(h, PROC(child), 0)
    return True
u.EnumWindows(PROC(top), 0)
print("posted" if done else "not found")
