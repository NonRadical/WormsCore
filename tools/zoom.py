# zoom.py <factor>: sets wkZoom's zoom in the running game by calling wkZoom_Set on a new thread (no input needed).
import ctypes, os, struct, sys
from ctypes import wintypes
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "pylib"))
import mem, pefile

DLL = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "wkZoom", "build", "wkZoom.dll")
pe = pefile.PE(DLL)
rva = next(e.address for e in pe.DIRECTORY_ENTRY_EXPORT.symbols if e.name == b"wkZoom_Set")
k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = wintypes.HANDLE
k32.CreateRemoteThread.restype = wintypes.HANDLE
k32.CreateRemoteThread.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p, wintypes.DWORD, ctypes.c_void_p]
h = k32.OpenProcess(0x43A, False, mem.PID)
bits = struct.unpack("<I", struct.pack("<f", float(sys.argv[1])))[0]
t = k32.CreateRemoteThread(h, None, 0, mem.module_base("wkZoom.dll") + rva, bits, 0, None)
if not t: raise SystemExit("CreateRemoteThread failed: %d" % ctypes.get_last_error())
k32.WaitForSingleObject(wintypes.HANDLE(t), 2000)
