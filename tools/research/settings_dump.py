import sys, struct, re, collections, zlib
sys.path.insert(0, sys.argv[2]); from common import PE
pe = PE(sys.argv[1]); m = pe.m; out = sys.argv[3]
va, vs, ro, rs = pe.secs['.data']
# name records: {name, 0, owner(ClassInfo in .data), idx}; group header: {name, 0, owner} directly before idx 0 record
fields = collections.defaultdict(dict)
for o in range(ro, ro+rs-32, 8):
    n, z, a, i = struct.unpack_from('<QQQQ', m, o)
    if z == 0 and i < 4096 and pe.isptr(a) and pe.isptr(n) and pe.secof(n) == '.rdata' and pe.secof(a) == '.data':
        s = pe.cstr(n)
        if s and (s[0].isalpha() or s[0] == '_'): fields[a].setdefault(i, (s, pe.off2va(o)))
groups = {}
for owner, fl in fields.items():
    if 0 not in fl: continue
    rec0 = fl[0][1]; gname = None
    for back in (0x18, 0x20, 0x28):
        n, z, a = struct.unpack_from('<QQQ', m, pe.va2off(rec0-back))
        if a == owner and pe.isptr(n):
            gname = pe.cstr(n); break
    info = pe.q(owner)  # ClassInfoData in typeinfo
    if info is None or pe.secof(info) != 'typeinfo': continue
    h, flags, size = struct.unpack_from('<IHH', m, pe.va2off(info)); w = struct.unpack_from('<HH', m, pe.va2off(info+0x28)); farr = pe.q(info+0x38)
    groups[owner] = dict(name=gname or f'?{owner:#x}', info=info, size=size, align=w[0], nfields=w[1], farr=farr, fields=fl, hash=h)
# type names by pointer: learn from usage
tname = collections.Counter(); typ = {}
def ftype(p):
    return typ.get(p, f"t_{p & 0xffffff:06x}")
rows = []; 
for owner, g in sorted(groups.items(), key=lambda kv: kv[1]['name']):
    fa = g['farr']
    for i in range(g['nfields']):
        if not fa or pe.secof(fa) != 'fieldinf': break
        h, fl, off, tp = struct.unpack_from('<IIQQ', m, pe.va2off(fa + i*0x18))
        nm = g['fields'].get(i, (None,))[0]
        rows.append((g['name'], i, nm, off, tp, h))
# infer primitive types from well-known names
hint = {'TimeScale':'float','MaxSimFps':'float','ForceUseSleepTimer':'bool','MaxVirtualTicks':'uint','WireframeEnable':'bool'}
for gn, i, nm, off, tp, h in rows:
    if nm in hint and tp not in typ: typ[tp] = hint[nm]
with open(out + '/settings_dump.txt', 'w') as f:
    cur = None
    for gn, i, nm, off, tp, h in rows:
        if gn != cur:
            g = next(v for v in groups.values() if v['name'] == gn); cur = gn
            f.write(f"\n[{gn}]  classinfo={[k for k,v in groups.items() if v is g][0]:#x} infodata={g['info']:#x} size={g['size']:#x} fields={g['nfields']} namehash={g['hash']:#010x}\n")
        f.write(f"  +{off:#06x} {ftype(tp):10s} {nm or '?'}   (idx {i}, hash {h:#010x})\n")
print(f"groups {len(groups)}, field rows {len(rows)}, named {sum(1 for r in rows if r[2])}")
print("group names:"); print(' '.join(sorted(g['name'] for g in groups.values())))
# hash function hunt on known (name, hash) pairs
pairs = [(r[2], r[5]) for r in rows if r[2]][:4000]
M = 0xffffffff
def mk(mult, seed, mode, low):
    def fn(s):
        h = seed
        for c in (s.lower() if low else s).encode():
            h = (((h*mult) & M) ^ c) if mode == 'mx' else ((((h ^ c))*mult) & M) if mode == 'xm' else ((h*mult + c) & M)
        return h
    return fn
cands = {}
for mult in (33, 0x01000193, 31, 65599, 37, 131):
    for seed in (5381, 0x811c9dc5, 0, 0xffffffff, 1):
        for mode in ('mx','xm','ma'):
            for low in (False, True): cands[f"mult={mult:#x} seed={seed:#x} {mode} lower={low}"] = mk(mult, seed, mode, low)
for low in (False, True):
    cands[f"crc32 lower={low}"] = (lambda s, low=low: zlib.crc32((s.lower() if low else s).encode()) & M)
    cands[f"~crc32 lower={low}"] = (lambda s, low=low: (~zlib.crc32((s.lower() if low else s).encode())) & M)
    cands[f"adler lower={low}"] = (lambda s, low=low: zlib.adler32((s.lower() if low else s).encode()) & M)
best = sorted(((sum(1 for n, h in pairs if fn(n) == h), k) for k, fn in cands.items()), reverse=True)[:4]
print("hash candidates (matches of", len(pairs), "):", best)
