import json, sys, collections, textwrap
T = json.load(open(sys.argv[1])); by = collections.defaultdict(set)
for t in T: by[t['module']].add(t['name'])
for mod in sys.argv[2].split(','):
    names = sorted(by.get(mod, [])); print(f"---- {mod} ({len(names)})"); print(textwrap.fill(' '.join(names), 235)[:int(sys.argv[3])])
print("---- key classes")
for k in sys.argv[4].split(','):
    for t in T:
        if t['name'] == k: print(f"{k}: module={t['module']} record={t['record']} size={t['size']:#x} flags={t['flags']:#x} super={t['super']} fns={t['fns'][:10]}")
