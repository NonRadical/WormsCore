# Experiment: overwrite the logical display size fields of the running match.
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mem
W, H = int(sys.argv[1]), int(sys.argv[2])
what = sys.argv[3] if len(sys.argv) > 3 else "dw"
s, r, w, d = mem.objects()
if "d" in what:
    for off, v in ((0x3548, W), (0x354C, H), (0x3558, W), (0x355C, H), (0x3560, W // 2), (0x3564, H // 2)):
        mem.wr(d + off, v)
if "w" in what:
    for off, v in ((0x77AC, W), (0x77B0, H), (0x77B4, H), (0x77B8, W), (0x77BC, H)):
        mem.wr(w + off, v)
