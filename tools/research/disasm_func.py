import sys, struct, bisect
import numpy as np, capstone
sys.path.insert(0, sys.argv[2]); from common import PE
pe = PE(sys.argv[1]); m = pe.m
va, vs, ro, rs = pe.secs['.pdata']; n = vs // 12
pd = np.frombuffer(m, dtype='<u4', count=n*3, offset=ro).reshape(n, 3); order = np.argsort(pd[:,0]); S = pd[order,0]; E = pd[order,1]
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64); md.detail = True
def dis(rva, maxins=60):
    i = bisect.bisect_right(S, rva) - 1; s, e = int(S[i]), int(E[i])
    print(f"== func {s:#x}-{e:#x} ({e-s} bytes)")
    code = m[pe.va2off(pe.base+s):pe.va2off(pe.base+s)+(e-s)]; c = 0
    for ins in md.disasm(code, pe.base+s):
        ann = ''
        for op in ins.operands:
            if op.type == capstone.x86.X86_OP_MEM and op.mem.base == capstone.x86.X86_REG_RIP:
                t = ins.address + ins.size + op.mem.disp; s2 = pe.cstr(t); ann = f"  ; {t:#x} [{pe.secof(t)}]" + (f' "{s2}"' if s2 else '')
            elif op.type == capstone.x86.X86_OP_IMM and pe.isptr(op.imm) and ins.mnemonic in ('call','jmp'):
                ann = f"  ; -> {op.imm - pe.base:#x}"
        print(f"  {ins.address - pe.base:#9x}  {ins.mnemonic:7s} {ins.op_str}{ann}"); c += 1
        if c >= maxins: print("  ..."); break
for a in sys.argv[3].split(','): dis(int(a, 16), int(sys.argv[4]) if len(sys.argv) > 4 else 60)
