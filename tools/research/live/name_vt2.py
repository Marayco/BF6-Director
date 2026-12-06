"""Exploration: name census vtables strictly (slot 0 returns a fixed class info), no walking into neighbours."""
import json, sys, os, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import exe as X
census = json.load(open(sys.argv[1]))
rows = []
for vt_s, count, samples in census['entries']:
    vt = int(vt_s, 16)
    f0 = X.q(vt)
    name = ''; kind = ''
    if X.sec(f0) in ('.text', 'ctr'):
        if f0 == X.GETTYPE_FROM_INSTANCE: kind = 'data'
        else:
            t = X.getter_target(f0)
            if t and X.sec(t) == '.data':
                r, n = X.class_of_classinfo(t)
                if r: kind = 'typed'; name = n or ('rec_%X' % r)
    rows.append((count, vt, kind, name, samples))
k = collections.Counter(r[2] for r in rows)
print('vtables %d: %s; typed with a name: %d; objects in typed vtables: %d' % (len(rows), dict(k), sum(1 for r in rows if r[2] == 'typed'), sum(r[0] for r in rows if r[2] == 'typed')))
with open(sys.argv[2], 'w', encoding='utf-8') as f:
    for count, vt, kind, name, samples in rows:
        f.write('%8d  0x%X  %-6s %-60s %s\n' % (count, vt, kind, name, ' '.join(samples[:4])))
