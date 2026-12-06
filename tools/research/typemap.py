import sys, struct, bisect, json, collections, time
import numpy as np, capstone
from capstone import x86 as X
sys.path.insert(0, sys.argv[2]); from common import PE
pe = PE(sys.argv[1]); m = pe.m; out = sys.argv[3]; GUIDFN = 0x487e810
t0 = time.time()
va, vs, ro, rs = pe.secs['.pdata']; n = vs // 12
pd = np.frombuffer(m, dtype='<u4', count=n*3, offset=ro).reshape(n, 3); order = np.argsort(pd[:,0]); S = pd[order,0].astype(np.int64); E = pd[order,1].astype(np.int64)
# 1. call sites of GUIDFN
sites = []
for sec in ('.text', 'ctr'):
    sva, svs, sro, srs = pe.secs[sec]; CH = 16 << 20
    for c0 in range(0, srs, CH):
        cnt = min(CH + 8, srs - c0); buf = np.frombuffer(m, dtype=np.uint8, count=cnt, offset=sro + c0); L = cnt - 5
        e8 = np.nonzero(buf[:L] == 0xE8)[0]
        if not len(e8): continue
        d = (buf[e8+1].astype(np.int64) | (buf[e8+2].astype(np.int64) << 8) | (buf[e8+3].astype(np.int64) << 16) | (buf[e8+4].astype(np.int64) << 24))
        d = np.where(d >= 1 << 31, d - (1 << 32), d); tgt = d + sva + c0 + e8 + 5
        for i in e8[tgt == GUIDFN]:
            if i < CH: sites.append(sva + c0 + int(i))
funcs = sorted(set(int(S[bisect.bisect_right(S, r) - 1]) for r in sites))
print(f"GUID-from-name call sites {len(sites)} in {len(funcs)} functions ({time.time()-t0:.0f}s)")
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64); md.detail = True
overlay = {}; recs = {}
def canon(r):
    nm = md.reg_name(r)
    for a, b in (('eax','rax'),('ecx','rcx'),('edx','rdx'),('ebx','rbx'),('esi','rsi'),('edi','rdi'),('ebp','rbp')):
        if nm == a: return b
    if nm and nm[0] == 'r' and nm[-1] == 'd' and nm[1:-1].isdigit(): return nm[:-1]
    return nm
for fs in funcs:
    i = bisect.bisect_right(S, fs) - 1; fe = int(E[i])
    if fe - fs > 6000: continue
    code = m[pe.va2off(pe.base+fs):pe.va2off(pe.base+fs)+(fe-fs)]; regs = {}; cur = None
    for ins in md.disasm(code, pe.base + fs):
        ops = ins.operands; mn = ins.mnemonic
        if mn == 'lea' and len(ops) == 2 and ops[1].type == X.X86_OP_MEM and ops[1].mem.base == X.X86_REG_RIP:
            regs[canon(ops[0].reg)] = ins.address + ins.size + ops[1].mem.disp
        elif mn == 'xor' and len(ops) == 2 and ops[0].type == X.X86_OP_REG and ops[1].type == X.X86_OP_REG and ops[0].reg == ops[1].reg:
            regs[canon(ops[0].reg)] = 0
        elif mn == 'call':
            if ops and ops[0].type == X.X86_OP_IMM and ops[0].imm - pe.base == GUIDFN:
                cur = (pe.cstr(regs.get('rdx', 0)) if regs.get('rdx') else None, pe.cstr(regs.get('r8', 0)) if regs.get('r8') else None)
            for r in ('rax','rcx','rdx','r8','r9','r10','r11'): regs.pop(r, None)
        elif mn in ('mov', 'movups', 'movaps', 'movdqu', 'movdqa') and len(ops) == 2 and ops[0].type == X.X86_OP_MEM and ops[0].mem.base == X.X86_REG_RIP:
            dst = ins.address + ins.size + ops[0].mem.disp
            if mn != 'mov':
                if cur and pe.secof(dst) == 'typeinfo': recs.setdefault(dst - 8, cur)
            elif ops[0].size == 8:
                if ops[1].type == X.X86_OP_REG:
                    v = regs.get(canon(ops[1].reg))
                    if v is not None: overlay.setdefault(dst, v)
                elif ops[1].type == X.X86_OP_IMM: overlay.setdefault(dst, ops[1].imm & 0xffffffffffffffff)
        elif mn == 'mov' and len(ops) == 2 and ops[0].type == X.X86_OP_REG:
            if ops[1].type == X.X86_OP_IMM: regs[canon(ops[0].reg)] = ops[1].imm
            elif ops[1].type == X.X86_OP_REG and canon(ops[1].reg) in regs: regs[canon(ops[0].reg)] = regs[canon(ops[1].reg)]
            else: regs.pop(canon(ops[0].reg), None)
        elif mn in ('ret', 'jmp'): pass
print(f"named typeinfo records {len(recs)}; overlay writes {len(overlay)} ({time.time()-t0:.0f}s)")
def Q(v):
    if v in overlay: return overlay[v]
    x = pe.q(v); return x if x is not None else 0
# ClassInfo objects: .data qwords pointing at named record bases (static) + overlay writes of record bases into .data
dva, dvs, dro, drs = pe.secs['.data']
dq = np.frombuffer(m, dtype='<u8', count=drs // 8, offset=dro)
rb = np.array(sorted(recs), dtype=np.uint64); idx = np.nonzero(np.isin(dq, rb))[0]
obj2rec = {pe.base + dva + int(i)*8: int(dq[i]) for i in idx}
for dst, v in overlay.items():
    if v in recs and pe.secof(dst) == '.data': obj2rec.setdefault(dst, v)
print(f"ClassInfo-like objects resolved {len(obj2rec)}")
def tname(p):
    if not p: return 'null'
    r = obj2rec.get(p)
    if r is None and p in recs: r = p
    return recs[r][0] if r in recs and recs[r][0] else f"?{p:#x}"
types = []
for base, (name, module) in recs.items():
    o = pe.va2off(base)
    if o is None: continue
    h, flags, size = struct.unpack_from('<IHH', m, o); w28 = Q(base + 0x28); align = w28 & 0xffff; nf = (w28 >> 16) & 0xffff
    sup = Q(base + 0x30); farr = Q(base + 0x38); fl = []
    if farr and pe.secof(farr) == 'fieldinf' and 0 < nf < 2000:
        fo = pe.va2off(farr)
        for k in range(nf):
            fh, ff, off, tp = struct.unpack_from('<IIQQ', m, fo + k*0x18); tp = overlay.get(farr + k*0x18 + 0x10, tp)
            fl.append(dict(hash=f"{fh:#010x}", flags=ff, offset=off, type=tname(tp)))
    types.append(dict(name=name or f"?{base:#x}", record=f"{base:#x}", module=module, hash=f"{h:#010x}", flags=flags, size=size, align=align, nfields=nf, super=tname(sup) if sup else None,
        fns=[f"{Q(base+k) - pe.base:#x}" for k in range(0x38, 0xb0, 8) if pe.secof(Q(base+k)) in (".text", "ctr")], fields=fl))
json.dump(types, open(out + '/typemap.json', 'w'), indent=0)
mods = collections.Counter(t["module"] for t in types)
print(f"type records written {len(types)}; distinct names {len(set(t[chr(110)+chr(97)+chr(109)+chr(101)] for t in types))}")
print("modules:", ', '.join(f"{k}:{v}" for k, v in mods.most_common(45)))
print(f"done in {time.time()-t0:.0f}s")
