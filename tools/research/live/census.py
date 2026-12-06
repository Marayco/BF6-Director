"""Exploration: census of live objects by vtable. Usage: census.py <pid> <out.json>"""
import json, sys, time, os
sys.path.insert(0, os.path.join(os.getcwd(), 'tools', 'live'))
from bf6live import Plugin

pid, out = int(sys.argv[1]), sys.argv[2]
with Plugin(pid) as plugin:
    info = plugin.command('info')
    base = int(info['base'], 16)
    sections = {s['name']: (base + int(s['rva'], 16), int(s['size'], 16)) for s in info['sections']}
    for name, (start, size) in sections.items():
        print(f'{name:10s} 0x{start:X} +0x{size:X}')
    rdata_lo = sections['.rdata'][0]
    rdata_hi = rdata_lo + sections['.rdata'][1]
    code_lo = sections['.text'][0]
    code_hi = sections['ctr'][0] + sections['ctr'][1]
    t = time.time()
    reply = plugin.command(f'census 0x{rdata_lo:X} 0x{rdata_hi:X} 0x{code_lo:X} 0x{code_hi:X} 400000 4 rw')
    print('census took %.1f s wall, %d ms in plugin; scanned %.2f GB in %d regions; distinct %d; complete %s' % (
        time.time() - t, reply['ms'], reply['scanned'] / 2**30, reply['regions'], reply['distinct'], reply['complete']))
    reply['sections'] = {k: [v[0], v[1]] for k, v in sections.items()}
    reply['time'] = time.strftime('%Y-%m-%dT%H:%M:%S')
    json.dump(reply, open(out, 'w'))
    print('total instances counted:', sum(e[1] for e in reply['entries']))
    for e in reply['entries'][:15]:
        print(e[0], e[1], e[2][:2])
