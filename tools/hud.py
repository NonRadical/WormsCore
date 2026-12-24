# Drives wkHud in the running game: hud.py hits [seconds] | hide <name-or-va>... | show | fixed <mode> | only <name-or-va>...
import os, struct, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "pylib"))
import mem, pefile

DLL = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "wkHud", "build", "wkHud.dll")
INC = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "wkHud", "src", "sites.txt")


def table_address(symbol=b"wkHud_table"):
    pe = pefile.PE(DLL)
    rva = next(e.address for e in pe.DIRECTORY_ENTRY_EXPORT.symbols if e.name == symbol)
    return mem.module_base("wkHud.dll") + rva


def names():
    out = []
    for line in open(INC):
        parts = line.split("#")[0].split()
        if parts: out.append((int(parts[0], 16), parts[1], parts[2]))
    return out


SITES = names()
T = table_address()


def read():
    raw = mem.rd(T, len(SITES) * 12)
    return [struct.unpack_from("<III", raw, i * 12) for i in range(len(SITES))]


def match(i, keys):
    va, kind, name = SITES[i]
    return any(k == name or k == "%x" % va or (k.endswith("*") and name.startswith(k[:-1])) for k in keys)


def set_hidden(pred):
    for i in range(len(SITES)):
        mem.wr(T + i * 12 + 8, 1 if pred(i) else 0)


cmd = sys.argv[1]
if cmd == "hits":
    a = read(); secs = float(sys.argv[2]) if len(sys.argv) > 2 else 1.0
    time.sleep(secs); b = read()
    for i, (va, kind, name) in enumerate(SITES):
        n = b[i][1] - a[i][1]
        if n: print("%x %-16s %-24s %6.1f/s%s" % (va, kind, name, n / secs, "  hidden" if b[i][2] else ""))
elif cmd == "hide":
    keys = sys.argv[2:]
    for i in range(len(SITES)):
        if match(i, keys): mem.wr(T + i * 12 + 8, 1)
elif cmd == "only":
    keys = sys.argv[2:]
    set_hidden(lambda i: SITES[i][1] != "TEXT" and not match(i, keys))
elif cmd == "fixed":
    # fixed <0|1|2>: fixed-size HUD on, off, or forced at normal zoom.
    mem.wr(table_address(b"wkHud_fixed_mode"), int(sys.argv[2]))
elif cmd == "show":
    set_hidden(lambda i: False)
