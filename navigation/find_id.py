# find_id.py <NAME>...: string-table index of a WA text id and the code sites that push that index.
import os, sys, struct
tools = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools")
sys.path.insert(0, os.path.join(tools, "pylib")); sys.path.append(tools)
import config, pefile
pe = pefile.PE(config.WA_EXE, fast_load=True)
d = pe.get_memory_mapped_image(); base = 0x400000
text = next(s for s in pe.sections if s.Name.startswith(b".text"))
t0, t1 = text.VirtualAddress, text.VirtualAddress + text.Misc_VirtualSize
first = d.find(b"TM_CPU_5\0")
for name in sys.argv[1:]:
    off = d.find(name.encode() + b"\0")
    ptr = d.find(struct.pack("<I", base + off))
    # Walk back to the start of the pointer table: entries are consecutive string pointers.
    start = ptr
    while True:
        v = struct.unpack_from("<I", d, start - 4)[0]
        if not (base < v < base + len(d)) : break
        start -= 4
    idx = (ptr - start) // 4
    sites = []
    for pat in (b"\x68" + struct.pack("<I", idx),):
        i = d.find(pat, t0)
        while 0 <= i < t1:
            sites.append(base + i); i = d.find(pat, i + 1)
    print(name, "table %x index %d (0x%x)" % (base + start, idx, idx), "push sites:", " ".join("%x" % s for s in sites[:20]))
