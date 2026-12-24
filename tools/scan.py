# Scans the game objects for dword fields holding the given values (plain and 16.16).
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mem
vals = [int(v) for v in sys.argv[1:]]
want = set(vals) | set(v << 16 for v in vals)
s, r, w, d = mem.objects()
def scan(name, a, n):
    raw = mem.rd(a, n)
    hits = []
    for i in range(0, n - 3, 4):
        v = struct.unpack_from("<i", raw, i)[0]
        if v in want:
            hits.append("+%04x=%s" % (i, v if v < 65536 else "%dfx" % (v >> 16)))
    print(name, " ".join(hits))
scan("display", d, 0x3600)
scan("world", w, 0x9000)
scan("runtime", r, 0x600)
scan("session", s, 0x200)
