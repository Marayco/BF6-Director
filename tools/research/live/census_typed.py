"""Exploration: census of reflected objects by class-info pointer. Usage: census_typed.py <pid> <out.json>"""
import json, sys, time, os, struct
sys.path.insert(0, os.path.join(os.getcwd(), 'tools', 'live'))
from bf6live import Plugin

pid, out = int(sys.argv[1]), sys.argv[2]
with Plugin(pid) as plugin:
    info = plugin.command('info')
    base = int(info['base'], 16)
    sections = {s['name']: (base + int(s['rva'], 16), int(s['size'], 16)) for s in info['sections']}
    data_lo, data_size = sections['.data']
    ti_lo, ti_size = sections['typeinfo']
    t = time.time()
    reply = plugin.command(f'census 0x{data_lo:X} 0x{data_lo + data_size:X} 0x{ti_lo:X} 0x{ti_lo + ti_size:X} 400000 6 private')
    print('census took %.1f s; scanned %.2f GB in %d regions; distinct %d; complete %s' % (
        time.time() - t, reply['scanned'] / 2**30, reply['regions'], reply['distinct'], reply['complete']))
    # class info -> type record, read live
    records = {}
    for e in reply['entries']:
        ci = int(e[0], 16)
        try:
            records[e[0]] = '0x%X' % struct.unpack('<Q', plugin.read(ci, 8))[0]
        except Exception as error:
            records[e[0]] = None
    reply['records'] = records
    reply['time'] = time.strftime('%Y-%m-%dT%H:%M:%S')
    json.dump(reply, open(out, 'w'))
    print('saved', out, 'entries', len(reply['entries']), 'instances', sum(e[1] for e in reply['entries']))
