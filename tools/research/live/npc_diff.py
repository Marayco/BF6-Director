"""Exploration: what in an NPC changes when the free camera moves?

Takes the AI soldiers nearest the free camera and reads each one's object and the objects it
points at: twice with the camera in one place, then twice with it somewhere else. A field
that is steady in each place but differs between the two depends on where the camera is.
That is where a soldier keeps what it is looking at.

  npc_diff.py [count] [dx dy dz]    how many soldiers (default 5), and how far the camera moves

It switches the free camera on and off: it changes what is on the screen of whoever is
playing.
"""
import math
import struct
import sys
import time

import numpy as np

from lv import *
from entities import walk

AI = 0x149974080          # ClassInfo of ClientSPAICharacterEntity
NODE = 0x98
XFORM = 0x13F0
SOLDIER_SIZE = 0x2000
CHILD_SIZE = 0x600


def objects(soldier):
    """The soldier and the objects it points at: {address: (label, size)}."""
    out = {soldier: ('self', SOLDIER_SIZE)}
    block = rd(soldier, SOLDIER_SIZE)
    for o in range(0, len(block) - 7, 8):
        p = struct.unpack_from('<Q', block, o)[0]
        if p < 0x10000 or p > 0x7FFFFFFFFFFF or (p & 7) or X.sec(p) or p in out:
            continue
        head = rd(p, 8)
        if head and X.sec(struct.unpack('<Q', head)[0]) == '.rdata':
            out[p] = ('+0x%X %s' % (o, what(p)), CHILD_SIZE)
    return out


def snapshot(objs):
    return {a: rd(a, size) for a, (label, size) in objs.items()}


def floats(block):
    return np.frombuffer(block[:len(block) // 4 * 4], dtype='<f4')


if __name__ == '__main__':
    count = int(sys.argv[1]) if len(sys.argv) > 1 else 5
    move = [float(v) for v in sys.argv[2:5]] if len(sys.argv) >= 5 else [5.0, 0.5, 5.0]
    print(P.command('freecam on'))
    try:
        time.sleep(0.5)
        s = P.command('fly state')
        here = (s['x'], s['y'], s['z'])
        near = []
        for node, ok in walk(AI):
            b = rd(node - NODE + XFORM + 0x30, 12)
            if b:
                near.append((math.dist(struct.unpack('<3f', b), here), node - NODE))
        near.sort()
        near = near[:count]
        print('soldiers:', ', '.join('0x%X at %.1f m' % (a, d) for d, a in near))
        objs = {}
        for d, soldier in near:
            for a, (label, size) in objects(soldier).items():
                objs.setdefault(a, ('0x%X %s' % (soldier, label), size))
        print('%d objects' % len(objs))
        time.sleep(3.0)
        a1 = snapshot(objs)
        time.sleep(1.0)
        a2 = snapshot(objs)
        P.command('fly to %f %f %f' % (here[0] + move[0], here[1] + move[1], here[2] + move[2]))
        time.sleep(4.0)
        b1 = snapshot(objs)
        time.sleep(1.0)
        b2 = snapshot(objs)
        P.command('fly to %f %f %f' % here)
        time.sleep(4.0)
        c1 = snapshot(objs)
        rows = []
        with np.errstate(invalid='ignore', over='ignore'):
            for a, (label, size) in objs.items():
                if not (a1[a] and a2[a] and b1[a] and b2[a] and c1[a]):
                    continue
                fa1, fa2, fb1, fb2, fc1 = (floats(x[a]) for x in (a1, a2, b1, b2, c1))
                steady = (np.abs(fa1 - fa2) < 1e-5) & (np.abs(fb1 - fb2) < 1e-5)
                differs = np.abs(fb1 - fa1) > 1e-3
                back = np.abs(fc1 - fa1) < 1e-2          # and comes back with the camera
                sane = np.isfinite(fa1) & np.isfinite(fb1) & (np.abs(fa1) < 1e5) & (np.abs(fb1) < 1e5)
                for i in np.nonzero(steady & differs & back & sane)[0]:
                    rows.append((label, a, int(i) * 4, float(fa1[i]), float(fb1[i])))
        print('%d fields follow the camera (steady in each place, different between, back again)' % len(rows))
        for label, a, off, va, vb in rows[:200]:
            print('  %-58s 0x%X +0x%03X  %10.4f -> %10.4f' % (label[:58], a, off, va, vb))
    finally:
        print(P.command('freecam off'))
