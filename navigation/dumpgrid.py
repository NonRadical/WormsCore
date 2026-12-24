# dumpgrid.py <out file>: saves the running match's land collision grid for wkNav\test\navtest (read-only).
import os, struct, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import mem
s, r, w, d = mem.objects()
if not w: sys.exit("no match is running")
grid = mem.u32(mem.u32(w + 0x20) + 0x914)
bits, bpp, stride, gw, gh = mem.u32(grid + 8), mem.i32(grid + 0xC), mem.i32(grid + 0x10), mem.i32(grid + 0x14), mem.i32(grid + 0x18)
open(sys.argv[1], "wb").write(struct.pack("<5i", gw, gh, stride, bpp, mem.i32(w + 0x5E0)) + mem.rd(bits, stride * gh))
print(gw, gh, stride, bpp)
