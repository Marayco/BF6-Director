"""Exploration: what the simulation time settings do to the running game.

  timescale.py measure [seconds]        soldier travel, sim ticks and camera updates per second
  timescale.py try <scale> [seconds]    write TimeScale, measure, put the old value back
  timescale.py set <scale>              write TimeScale and leave it

The rates come from table probes on the game view (slot 28, called once a simulation tick)
and on the free camera (slot 17, its update), which this adds if they are missing.
"""
import math
import struct
import sys
import time

from lv import *
from entities import walk

CLASSES = {'ClientSoldierEntity': 0x149AE3B00, 'ClientBFSoldierEntity': 0x149964310,
           'ClientSPAICharacterEntity': 0x149974080}
NODE = 0x98
XFORM = 0x13F0
ROOT = 0x14986C4F8
SETTINGS = 0x149856950


def settings_instance(name):
    """Walks the settings manager's name map for one group."""
    manager = u64(SETTINGS)
    buckets = u64(manager + 0xA8)
    count = struct.unpack('<I', rd(manager + 0xB0, 4))[0]
    h = 5381
    for c in name.lower():
        h = ((h * 33) ^ ord(c)) & 0xFFFFFFFF
    node = u64(buckets + 8 * (h % count))
    while node:
        text = P.cstr(u64(node))
        if text.lower() == name.lower():
            return u64(node + 8)
        node = u64(node + 0x40)
    return None


def f32(a):
    b = rd(a, 4)
    return struct.unpack('<f', b)[0] if b else None


def positions():
    out = {}
    for ci in CLASSES.values():
        for node, ok in walk(ci):
            b = rd(node - NODE + XFORM + 0x30, 12)
            if b:
                out[node - NODE] = struct.unpack('<3f', b)
    return out


def hits(obj, slot):
    for probe in P.command('vprobe list')['probes']:
        if int(probe['object'], 16) == obj:
            for s in probe['passed']:
                if s['slot'] == slot:
                    return s['hits']
    return 0


def measure(seconds):
    gv = u64(u64(ROOT) + 0xB0)
    fc = u64(gv + 0xC8)
    watched = {int(p['object'], 16) for p in P.command('vprobe list')['probes']}
    for obj in (gv, fc):
        if obj not in watched:
            P.command('vprobe add 0x%X' % obj)
    a = positions()
    h0 = (hits(gv, 28), hits(fc, 17), hits(fc, 27))
    t0 = time.time()
    time.sleep(seconds)
    b = positions()
    h1 = (hits(gv, 28), hits(fc, 17), hits(fc, 27))
    dt = time.time() - t0
    moved = sorted((math.dist(b[e], a[e]) / dt for e in b if e in a), reverse=True)
    total = sum(moved)
    return {'seconds': round(dt, 2), 'soldiers': len(b), 'moving': sum(1 for m in moved if m > 0.05),
            'travel_m_per_s': round(total, 3), 'fastest': [round(m, 2) for m in moved[:4]],
            'sim_ticks_per_s': round((h1[0] - h0[0]) / dt, 1),
            'camera_updates_per_s': round((h1[1] - h0[1]) / dt, 1),
            'camera_steps_per_s': round((h1[2] - h0[2]) / dt, 1)}


if __name__ == '__main__':
    verb = sys.argv[1] if len(sys.argv) > 1 else 'measure'
    instance = settings_instance('SimulationTime')
    scale_at = instance + 0x20
    print('SimulationTime 0x%X  TimeScale %.4f' % (instance, f32(scale_at)))
    if verb == 'measure':
        print(measure(float(sys.argv[2]) if len(sys.argv) > 2 else 3.0))
    elif verb == 'try':
        before = f32(scale_at)
        wanted = float(sys.argv[2])
        seconds = float(sys.argv[3]) if len(sys.argv) > 3 else 4.0
        try:
            P.write(scale_at, struct.pack('<f', wanted))
            time.sleep(0.3)
            print('wrote %.4f, reads %.4f' % (wanted, f32(scale_at)))
            print(measure(seconds))
            print('still reads %.4f' % f32(scale_at))
        finally:
            P.write(scale_at, struct.pack('<f', before))
            print('put back %.4f, reads %.4f' % (before, f32(scale_at)))
    elif verb == 'set':
        P.write(scale_at, struct.pack('<f', float(sys.argv[2])))
        print('reads %.4f' % f32(scale_at))
