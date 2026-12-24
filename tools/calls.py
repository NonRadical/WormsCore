# calls.py <from> <to>: direct calls made in an address range of WA.exe, with each target's stack clean-up.
import sys, os, struct
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "pylib"))
import pefile, capstone
pe = pefile.PE(os.environ.get("WA_EXE", "F:/Steam/steamapps/common/Worms Armageddon/WA.exe"), fast_load=True)
d = pe.get_memory_mapped_image(); base = 0x400000
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
def rets(va):
    # Operands of every ret up to the padding after the function.
    out = set()
    for ins in md.disasm(d[va - base:va - base + 0x3000], va):
        if ins.mnemonic == "ret": out.add(int(ins.op_str, 16) if ins.op_str else 0)
        if ins.mnemonic == "int3": break
    return sorted(out)
if __name__ == "__main__":
    a, b = int(sys.argv[1], 16), int(sys.argv[2], 16)
    for ins in md.disasm(d[a - base:b - base], a):
        if ins.mnemonic == "call":
            if ins.op_str.startswith("0x"):
                t = int(ins.op_str, 16)
                print("%x call %x ret%s" % (ins.address, t, rets(t)))
            else:
                print("%x call %s" % (ins.address, ins.op_str))
