import json, sys, collections, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import exe as X
census = json.load(open(sys.argv[1]))
rows = []
for ci_s, count, samples in census['entries']:
    rec_s = census['records'].get(ci_s)
    rec = int(rec_s, 16) if rec_s else 0
    info = X.rec_info.get(rec)
    rows.append((count, int(ci_s, 16), rec, info['name'] if info else '', info['size'] if info else 0, info.get('module', '') if info else '', samples))
tot = sum(r[0] for r in rows)
named = [r for r in rows if r[3]]
print('class infos referenced from the heap: %d; named: %d; references total %d, to named classes %d (%.0f%%)' % (
    len(rows), len(named), tot, sum(r[0] for r in named), 100.0 * sum(r[0] for r in named) / tot))
with open(sys.argv[2], 'w', encoding='utf-8') as f:
    for count, ci, rec, name, size, module, samples in rows:
        f.write('%8d  ci 0x%X  rec 0x%X  %-56s size %-6d %-28s %s\n' % (count, ci, rec, name, size, module, ' '.join(samples[:4])))
mods = collections.Counter()
for r in named: mods[r[5]] += r[0]
print('by module:', mods.most_common(25))
print('--- top named')
for count, ci, rec, name, size, module, samples in named[:60]:
    print('%8d  %-50s size %-6d %-22s %s' % (count, name, size, module, samples[0]))
