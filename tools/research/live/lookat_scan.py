"""Exploration: which soldier objects hold the free camera's position?

NPCs look at the free camera. This parks the free camera at a spot nothing else is at and
reads every soldier (the player's and the AI's) and every object a soldier points at,
looking for that position. A field that holds it is where a soldier is told what to look at.

  lookat_scan.py [dx dy dz]     offset of the parking spot from where the camera starts

It switches the free camera on and off: it changes what is on the screen of whoever is
playing.
"""
import struct
import sys
import time

import numpy as np

from lv import *
from entities import walk

CLASSES = {'ClientSoldierEntity': 0x149AE3B00, 'ClientBFSoldierEntity': 0x149964310,
           'ClientSPAICharacterEntity': 0x149974080}
NODE = 0x98
ROOT = 0x14986C4F8
SOLDIER_SIZE = 0x2000
CHILD_SIZE = 0x800


def soldiers():
    out = []
    for name, ci in CLASSES.items():
        for node, ok in walk(ci):
            out.append((name, node - NODE))
    return out


def triples(block, target, tolerance=0.01):
    """Offsets in `block` of three floats equal to `target`."""
    n = len(block) // 4
    a = np.frombuffer(block, dtype='<f4', count=n)
    if n < 3:
        return []
    ok = (np.abs(a[:-2] - target[0]) < tolerance) & (np.abs(a[1:-1] - target[1]) < tolerance) & \
         (np.abs(a[2:] - target[2]) < tolerance)
    return [int(i) * 4 for i in np.nonzero(ok)[0]]


def scan(target):
    seen = set()
    rows = []
    for name, base in soldiers():
        block = rd(base, SOLDIER_SIZE)
        if not block:
            continue
        for off in triples(block, target):
            rows.append((name, base, 'self', base, off))
        for o in range(0, len(block) - 7, 8):
            p = struct.unpack_from('<Q', block, o)[0]
            if p < 0x10000 or p > 0x7FFFFFFFFFFF or X.sec(p) or p in seen or (p & 7):
                continue
            seen.add(p)
            child = rd(p, CHILD_SIZE)
            if not child:
                continue
            for off in triples(child, target):
                rows.append((name, base, '+0x%X -> %s' % (o, what(p) or 'heap'), p, off))
    return rows


if __name__ == '__main__':
    offset = [float(v) for v in sys.argv[1:4]] if len(sys.argv) >= 4 else [2.75, 1.25, -2.25]
    print(P.command('freecam on'))
    try:
        time.sleep(0.5)
        s = P.command('fly state')
        target = (s['x'] + offset[0], s['y'] + offset[1], s['z'] + offset[2])
        P.command('fly to %f %f %f' % target)
        time.sleep(2.0)
        camera = u64(u64(u64(ROOT) + 0xB0) + 0xC8)
        target = struct.unpack('<3f', rd(camera + 0x1B0, 12))
        print('camera parked at (%.3f, %.3f, %.3f)' % target)
        local = u64(u64(u64(0x1498760E0) + 0x358) + 0xC0)
        print('the player\'s soldier: 0x%X' % local)
        rows = scan(target)
        print('%d fields hold the camera position' % len(rows))
        for name, base, how, obj, off in rows:
            print('  %-26s 0x%X%s  %s  0x%X +0x%X' % (name, base, ' (player)' if base == local else '', how, obj, off))
    finally:
        print(P.command('freecam off'))
