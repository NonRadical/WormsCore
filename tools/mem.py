# Reads and writes the running WA.exe: mem.py info | r <addr> [n] | w <addr> <value> | chain <base> <off>...
import ctypes, struct, subprocess, sys
from ctypes import wintypes

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = wintypes.HANDLE
k32.ReadProcessMemory.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p]
k32.WriteProcessMemory.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p]


def pid():
    out = subprocess.check_output(["tasklist", "/FI", "IMAGENAME eq WA.exe", "/FO", "CSV", "/NH"], text=True)
    for line in out.splitlines():
        parts = line.split(",")
        if len(parts) > 1 and "WA.exe" in parts[0]:
            return int(parts[1].strip('"'))
    sys.exit("WA.exe is not running")


PID = pid()
H = k32.OpenProcess(0x38 | 0x400, False, PID)


def image_base():
    cmd = "(Get-Process -Id %d).MainModule.BaseAddress.ToInt64()" % PID
    return int(subprocess.check_output(["powershell", "-NoProfile", "-Command", cmd], text=True).strip())


# WA.exe is relocated, so static addresses from the file need this added.
DELTA = image_base() - 0x400000


def module_base(name):
    # Base address of a module of the 32-bit game, by file name.
    psapi = ctypes.WinDLL("psapi")
    mods = (ctypes.c_void_p * 1024)()
    need = wintypes.DWORD()
    psapi.EnumProcessModulesEx(wintypes.HANDLE(H), mods, ctypes.sizeof(mods), ctypes.byref(need), 1)
    buf = ctypes.create_string_buffer(260)
    for i in range(need.value // ctypes.sizeof(ctypes.c_void_p)):
        psapi.GetModuleBaseNameA(wintypes.HANDLE(H), ctypes.c_void_p(mods[i]), buf, 260)
        if buf.value.decode().lower() == name.lower():
            return mods[i]
    raise OSError(name + " is not loaded")


def rd(addr, n=4):
    buf = ctypes.create_string_buffer(n)
    if not k32.ReadProcessMemory(H, addr, buf, n, None):
        raise OSError("read failed at %08x" % addr)
    return buf.raw


def u32(addr):
    return struct.unpack("<I", rd(addr))[0]


def i32(addr):
    return struct.unpack("<i", rd(addr))[0]


def wr(addr, value):
    data = struct.pack("<i", value)
    if not k32.WriteProcessMemory(H, addr, data, 4, None):
        raise OSError("write failed at %08x" % addr)


def objects():
    session = u32(0x7A0884 + DELTA)
    runtime = u32(session + 0xA0) if session else 0
    world = u32(runtime + 0x488) if runtime else 0
    display = u32(world + 4) if world else 0
    return session, runtime, world, display


if __name__ == "__main__":
    cmd = sys.argv[1]
    if cmd == "info":
        s, r, w, d = objects()
        print("image delta %x" % DELTA)
        print("session %08x runtime %08x world %08x display %08x" % (s, r, w, d))
        if w:
            print("viewport", i32(w + 0x77AC), i32(w + 0x77B0), "view centre", i32(w + 0x8CEC) / 65536, i32(w + 0x8CF0) / 65536)
        if d:
            print("display size", i32(d + 0x3548), i32(d + 0x354C), "view", i32(d + 0x3560), i32(d + 0x3564))
    elif cmd == "r":
        a = int(sys.argv[2], 16)
        n = int(sys.argv[3]) if len(sys.argv) > 3 else 16
        raw = rd(a, n * 4)
        for i in range(0, n):
            v = struct.unpack_from("<i", raw, i * 4)[0]
            print("%08x  %08x  %d" % (a + i * 4, v & 0xFFFFFFFF, v))
    elif cmd == "w":
        wr(int(sys.argv[2], 16), int(sys.argv[3], 0))
    elif cmd == "find":
        # find <base> <length> <value>: offsets of a dword value inside an object.
        a = int(sys.argv[2], 16)
        n = int(sys.argv[3], 0)
        v = int(sys.argv[4], 0)
        raw = rd(a, n)
        for i in range(0, n - 3, 4):
            if struct.unpack_from("<i", raw, i)[0] == v:
                print("+%04x" % i)
