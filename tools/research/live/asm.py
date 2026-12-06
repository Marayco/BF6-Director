"""Exploration: disassemble from the exe copy (static), with function bounds from .pdata."""
import sys, os, struct, bisect
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import exe as X
import capstone
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
md.detail = True
_pd = None
def pdata():
    global _pd
    if _pd is None:
        s = next(s for s in X.secs if s[0] == '.pdata')
        n = s[2] // 12
        raw = X.exe[s[3]:s[3] + n * 12]
        _pd = sorted((X.BASE + b, X.BASE + e) for b, e, u in struct.iter_unpack('<III', raw) if b)
    return _pd
def bounds(va):
    p = pdata()
    i = bisect.bisect_right(p, (va, 1 << 62)) - 1
    if i >= 0 and p[i][0] <= va < p[i][1]: return p[i]
    return None
def name_of(va):
    s = X.sec(va)
    if s == '.data':
        r, n = X.class_of_classinfo(va)
        if n: return 'ClassInfo<%s>' % n
    if s == '.rdata':
        f0 = X.q(va)
        if X.sec(f0) in ('.text', 'ctr'):
            t = X.getter_target(f0)
            if t:
                r, n = X.class_of_classinfo(t)
                if n: return 'vtable<%s>' % n
        o = X.off(va)
        if o is not None:
            raw = X.exe[o:o + 48]
            z = raw.find(b'\0')
            if z >= 4 and all(32 <= c < 127 for c in raw[:z]): return '"%s"' % raw[:z].decode()
    return s or ''
def dis(va, n=None, maxins=400, out=print):
    b = bounds(va)
    end = b[1] if b and n is None else va + (n or 0x80)
    code = X.code(va, end - va)
    k = 0
    for ins in md.disasm(code, va):
        note = ''
        for op in ins.operands:
            if op.type == capstone.x86.X86_OP_MEM and op.mem.base == capstone.x86.X86_REG_RIP:
                t = ins.address + ins.size + op.mem.disp
                note = '  ; 0x%X %s' % (t, name_of(t))
            elif op.type == capstone.x86.X86_OP_IMM and ins.mnemonic in ('call', 'jmp'):
                pass
        out('  %X  %-8s %s%s' % (ins.address, ins.mnemonic, ins.op_str, note))
        k += 1
        if k >= maxins: out('  ...'); break
    return end
if __name__ == '__main__':
    va = int(sys.argv[1], 16)
    if len(sys.argv) > 2 and sys.argv[2] == 'vt':
        cnt = int(sys.argv[3]) if len(sys.argv) > 3 else 64
        for i in range(cnt):
            f = X.q(va + i * 8)
            if X.sec(f) not in ('.text', 'ctr'): break
            b = bounds(f)
            t = X.getter_target(f)
            print('  [%2d] +0x%03X  0x%X  size %-5s %s' % (i, i * 8, f, ('0x%X' % (b[1] - b[0])) if b else '?', ('-> ' + name_of(t)) if t else ''))
    else:
        b = bounds(va)
        print('function 0x%X..0x%X' % b if b else 'no .pdata entry')
        dis(va, int(sys.argv[2], 16) if len(sys.argv) > 2 else None)
