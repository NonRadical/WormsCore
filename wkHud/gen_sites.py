# Turns src/sites.txt (address kind name [stack bytes] [fix=mode]) into src/sites.inc and MAP.md, checking each site against WA.exe.
import os, struct, sys
here = os.path.dirname(os.path.abspath(__file__))
tools = os.path.join(here, "..", "tools")
sys.path.insert(0, os.path.join(tools, "pylib")); sys.path.append(tools)
import capstone, config, pefile
exe = sys.argv[1] if len(sys.argv) > 1 else config.WA_EXE
pe = pefile.PE(exe, fast_load=True)
d = pe.get_memory_mapped_image(); base = 0x400000
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)

def stack_bytes(va):
    # The target's first ret tells how many argument bytes it removes.
    for ins in md.disasm(d[va - base:va - base + 0x4000], va):
        if ins.mnemonic == "ret": return int(ins.op_str, 16) if ins.op_str else 0
        if ins.mnemonic == "int3": break
    raise SystemExit("target %x: no ret found" % va)

lines, names, doc = [], set(), ["# wkHud site map", "",
    "Generated from `src/sites.txt` by `gen_sites.py`. Addresses are WA.exe 3.8.1 as linked at 0x400000.",
    "\"seen\" = confirmed by hiding it in a running match, \"read\" = taken from the code only.",
    "\"Fixed size\" = the piece keeps its size when the view is zoomed, held at that window edge (tl, bc, ...) or at its world position.", ""]
for full in open(os.path.join(here, "src", "sites.txt"), encoding="utf-8"):
    full = full.rstrip("\n")
    if full.startswith("# ---"):
        doc += ["", "## " + full[5:].strip(), "", "| Site | Kind | Address | Fixed size | Status | Draws |", "|---|---|---|---|---|---|"]
        continue
    note = full.split("#", 1)[1].strip() if "#" in full else ""
    raw = full.split("#")[0].split()
    if not raw: continue
    va, kind, name = int(raw[0], 16), raw[1], raw[2]
    off = va - base
    if d[off] != 0xE8: raise SystemExit("%x is not a call" % va)
    target = va + 5 + struct.unpack_from("<i", d, off + 1)[0]
    if name in names: raise SystemExit("duplicate %s" % name)
    names.add(name)
    extra = raw[3:]
    fix = next((e[4:].upper() for e in extra if e.startswith("fix=")), "NONE")
    sizes = [e for e in extra if not e.startswith("fix=")]
    size = int(sizes[0], 0) if sizes else stack_bytes(target)
    kind_name = "".join(part.capitalize() for part in kind.split("_"))
    fix_name = fix if len(fix) == 2 else fix.capitalize()
    lines.append('SITE(0x%X, 0x%X, 0x%X, EWkHudKind::%s, "%s", Fix%s)' % (va, target, size, kind_name, name, fix_name))
    status, _, what = note.partition(":")
    doc.append("| `%s` | %s | 0x%X | %s | %s | %s |" % (name, kind, va, "" if fix == "NONE" else fix.lower(), status.strip(), what.strip()))
open(os.path.join(here, "src", "sites.inc"), "w").write("\n".join(lines) + "\n")
open(os.path.join(here, "MAP.md"), "w", encoding="utf-8").write("\n".join(doc) + "\n")
print("%d sites" % len(lines))
