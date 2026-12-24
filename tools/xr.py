# xr.py <va>...: for each address, the enclosing function start and the call sites that reach that function.
import sys, os, struct
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "pylib"))
import pefile
pe = pefile.PE(os.environ.get("WA_EXE", "F:/Steam/steamapps/common/Worms Armageddon/WA.exe"), fast_load=True)
d = pe.get_memory_mapped_image(); base = 0x400000
text = next(s for s in pe.sections if s.Name.startswith(b".text"))
t0 = text.VirtualAddress; t1 = t0 + text.Misc_VirtualSize
def start(off):
    # A function starts after int3 padding or after a ret followed by alignment.
    while not (d[off - 1] == 0xCC and d[off] != 0xCC): off -= 1
    return off
calls = {}
for i in range(t0, t1 - 5):
    if d[i] in (0xE8, 0xE9):
        tgt = i + 5 + struct.unpack_from("<i", d, i + 1)[0]
        if t0 <= tgt < t1: calls.setdefault(tgt, []).append(i)
def refs(off):
    pat = struct.pack("<I", base + off); out = []; i = d.find(pat)
    while i >= 0:
        out.append(i); i = d.find(pat, i + 1)
    return out
for a in sys.argv[1:]:
    off = int(a, 16) - base; s = start(off)
    cs = ["%x(in %x)" % (base + c, base + start(c)) for c in calls.get(s, [])]
    rs = ["%x" % (base + r) for r in refs(s)]
    print("%s: func %x  calls: %s  ptr-refs: %s" % (a, base + s, " ".join(cs) or "-", " ".join(rs) or "-"))
