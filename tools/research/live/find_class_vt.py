"""Exploration: which vtables belong to the classes whose names match a pattern, and how many live objects carry them."""
import json, sys, re, struct, os, bisect, pickle
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import exe as X
cache = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'getters.pickle')
if os.path.exists(cache):
    getters, slots_of = pickle.load(open(cache, 'rb'))
else:
    getters = {}          # function -> class info
    pat = re.compile(rb'\x48\x8d\x05....\xc3', re.S)
    for name, start, vsize, raw, rsize in X.secs:
        if name not in ('.text', 'ctr'): continue
        blob = X.exe[raw:raw + rsize]
        for m in pat.finditer(blob):
            fn = start + m.start()
            tgt = fn + 7 + struct.unpack_from('<i', blob, m.start() + 3)[0]
            if X.sec(tgt) == '.data' and X.ci_record(tgt):
                getters[fn] = tgt
    # every .rdata slot that holds a getter
    slots_of = {}
    for name, start, vsize, raw, rsize in X.secs:
        if name != '.rdata': continue
        n = rsize // 8
        vals = struct.unpack_from('<%dQ' % n, X.exe, raw)
        for i, v in enumerate(vals):
            if v in getters: slots_of.setdefault(v, []).append(start + i * 8)
    pickle.dump((getters, slots_of), open(cache, 'wb'))
print('getter functions: %d; held in %d .rdata slots' % (len(getters), sum(len(v) for v in slots_of.values())))
census = json.load(open(sys.argv[1]))
vts = sorted(int(e[0], 16) for e in census['entries'])
info = {int(e[0], 16): e for e in census['entries']}
want = re.compile(sys.argv[2])
rows = []
for fn, ci in getters.items():
    rec = X.ci_record(ci)
    name = X.rec_name.get(rec)
    if not name or not want.search(name): continue
    for slot in slots_of.get(fn, []):
        i = bisect.bisect_right(vts, slot) - 1
        if i < 0: continue
        vt = vts[i]
        idx = (slot - vt) // 8
        if idx > 400: 
            rows.append((0, name, 0, slot, idx, []))
            continue
        e = info[vt]
        rows.append((e[1], name, vt, slot, idx, e[2]))
rows.sort(key=lambda r: (-r[0], r[1]))
for count, name, vt, slot, idx, samples in rows:
    print('%6d  %-44s vt 0x%X slot %-3d (at 0x%X)  %s' % (count, name, vt, idx, slot, ' '.join(samples[:4])))
