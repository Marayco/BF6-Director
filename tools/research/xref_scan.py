import sys, struct, bisect, json, collections
import numpy as np
sys.path.insert(0, sys.argv[2]); from common import PE
pe = PE(sys.argv[1]); m = pe.m; out = sys.argv[3]
names = sys.argv[4].split(',')
# .pdata -> function starts/ends
va, vs, ro, rs = pe.secs['.pdata']; n = vs // 12
pd = np.frombuffer(m, dtype='<u4', count=n*3, offset=ro).reshape(n, 3)
starts = pd[:,0].astype(np.int64); ends = pd[:,1].astype(np.int64)
order = np.argsort(starts); starts = starts[order]; ends = ends[order]
print(f".pdata entries {n}")
def func_of(rva):
    i = bisect.bisect_right(starts, rva) - 1
    if i >= 0 and starts[i] <= rva < ends[i]: return int(starts[i])
    return None
targets = {}
for nm in names:
    needle = b'\0' + nm.encode() + b'\0'; o = m.find(needle)
    while o != -1:
        v = pe.off2va(o+1)
        if v: targets[v - pe.base] = nm
        o = m.find(needle, o+1)
tarr = np.array(sorted(targets), dtype=np.int64); print(f"targets {len(tarr)} for {len(names)} names")
hits = collections.defaultdict(list)
for sec in ('.text', 'ctr'):
    sva, svs, sro, srs = pe.secs[sec]; CH = 16 << 20
    for c0 in range(0, srs, CH):
        buf = np.frombuffer(m, dtype=np.uint8, count=min(CH + 8, srs - c0 + 0) if c0 + CH + 8 <= srs else srs - c0, offset=sro + c0)
        L = len(buf) - 4
        if L <= 0: continue
        d = (buf[0:L].astype(np.int64) | (buf[1:L+1].astype(np.int64) << 8) | (buf[2:L+2].astype(np.int64) << 16) | (buf[3:L+3].astype(np.int64) << 24))
        d = np.where(d >= 1 << 31, d - (1 << 32), d)
        tgt = d + (sva + c0 + 4) + np.arange(L, dtype=np.int64)
        idx = np.nonzero(np.isin(tgt, tarr))[0]
        for i in idx:
            i = int(i)
            if i < 3 or i >= min(CH, L): continue
            modrm = int(buf[i-1]); op = int(buf[i-2]); rex = int(buf[i-3])
            if (modrm & 0xC7) != 0x05: continue
            kind = 'lea' if op == 0x8D else f'op{op:02x}'
            rva = sva + c0 + i - (3 if (rex & 0xF0) == 0x40 else 2)
            hits[targets[int(tgt[i])]].append((rva, kind, func_of(rva)))
        del d, tgt
res = {}
for nm in names:
    hs = hits.get(nm, []); fs = collections.Counter(f for _, k, f in hs if f is not None)
    res[nm] = [dict(ref=f"{r:#x}", kind=k, func=(f"{f:#x}" if f is not None else None)) for r, k, f in hs]
    print(f"{nm}: {len(hs)} refs in {len(fs)} funcs: " + ', '.join(f"{f:#x}" for f in list(fs)[:6]))
json.dump(res, open(out + '/xrefs_strings.json', 'w'), indent=1)
