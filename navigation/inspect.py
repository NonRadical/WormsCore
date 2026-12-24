# Dumps the collision manager's objects and their shapes from the running match.
import os, sys, struct
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import mem
D = mem.DELTA
s, r, w, d = mem.objects()
mgr = mem.u32(w + 0x528)
print("world %08x mgr %08x vt %08x land %08x" % (w, mgr, mem.u32(mgr) - D, mem.u32(w + 0x20)))
seen = {}
for b in range(32):
    cnt = mem.i32(mgr + 0x28 + b * 16 + 8)
    arr = mem.u32(mgr + 0x28 + b * 16 + 12)
    for i in range(cnt):
        o = mem.u32(arr + i * 4)
        if not o: continue
        sh = mem.u32(o + 0xDC)
        print("bucket %2d obj %08x vt %06x kind %x pos %7.1f %7.1f +30=%x +34=%x +38=%x shape %08x" % (
            b, o, mem.u32(o) - D, mem.u32(o + 0x20), mem.i32(o + 0x84) / 65536, mem.i32(o + 0x88) / 65536,
            mem.u32(o + 0x30), mem.u32(o + 0x34), mem.u32(o + 0x38), sh))
        seen[sh] = 1
for sh in seen:
    if not sh: continue
    raw = mem.rd(sh, 0x40)
    v = struct.unpack("<16i", raw)
    print("shape %08x vt %06x :" % (sh, (v[0] - D) & 0xFFFFFFFF), " ".join("%x" % (x & 0xFFFFFFFF) for x in v[1:]))
print("table:", " ".join("%08x" % mem.u32(w + 0x464 + i * 4) for i in range(12)))
