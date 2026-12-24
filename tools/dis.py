# Disassemble WA.exe: dis.py <va> [count] | dis.py xref <va> | dis.py imm <value>
import sys, os, struct
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "pylib"))
import capstone, pefile

EXE = os.environ.get("WA_EXE", "F:/Steam/steamapps/common/Worms Armageddon/WA.exe")
pe = pefile.PE(EXE, fast_load=True)
base = pe.OPTIONAL_HEADER.ImageBase
data = pe.get_memory_mapped_image()
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
text = next(s for s in pe.sections if s.Name.startswith(b".text"))
t0 = base + text.VirtualAddress
t1 = t0 + text.Misc_VirtualSize


def dis(va, count):
    off = va - base
    for i, ins in enumerate(md.disasm(data[off:off + count * 16], va)):
        if i >= count:
            break
        print("%08x  %-8s %s" % (ins.address, ins.mnemonic, ins.op_str))


def xref(target):
    # Relative calls and jumps to the target, plus absolute dword references.
    code = data[t0 - base:t1 - base]
    for i in range(len(code) - 5):
        if code[i] in (0xE8, 0xE9):
            rel = struct.unpack_from("<i", code, i + 1)[0]
            if t0 + i + 5 + rel == target:
                print("%08x  %s" % (t0 + i, "call" if code[i] == 0xE8 else "jmp"))
    pat = struct.pack("<I", target)
    i = data.find(pat)
    while i >= 0:
        print("%08x  dword" % (base + i))
        i = data.find(pat, i + 1)


def imm(value):
    pat = struct.pack("<I", value)
    code = data[t0 - base:t1 - base]
    i = code.find(pat)
    while i >= 0:
        print("%08x" % (t0 + i))
        i = code.find(pat, i + 1)


def start(va):
    # Nearest preceding int3 padding marks the function start.
    off = va - base
    while not (data[off - 1] == 0xCC and data[off] != 0xCC):
        off -= 1
    return base + off


if sys.argv[1] == "func":
    va = int(sys.argv[2], 16)
    s0 = start(va)
    dis(s0, int(sys.argv[3]) if len(sys.argv) > 3 else 200)
elif sys.argv[1] == "xref":
    xref(int(sys.argv[2], 16))
elif sys.argv[1] == "imm":
    imm(int(sys.argv[2], 16))
else:
    dis(int(sys.argv[1], 16), int(sys.argv[2]) if len(sys.argv) > 2 else 60)
