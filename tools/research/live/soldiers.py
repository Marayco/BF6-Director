"""Exploration: every client soldier in the level with its world position, twice, to see who moves."""
import sys, time, struct, math
from lv import *
from entities import walk
CLASSES = {'ClientSoldierEntity': 0x149AE3B00, 'ClientBFSoldierEntity': 0x149964310, 'ClientSPAICharacterEntity': 0x149974080}
NODE = 0x98; XFORM = 0x13F0
def snapshot():
    out = {}
    for name, ci in CLASSES.items():
        for node, ok in walk(ci):
            e = node - NODE
            b = rd(e + XFORM, 0x40)
            if not b: continue
            f = struct.unpack('<16f', b)
            out[e] = (name, f[12:15], (f[8], f[9], f[10]), u64(e + 0xF8))
    return out
a = snapshot(); time.sleep(float(sys.argv[1]) if len(sys.argv) > 1 else 2.0); b = snapshot()
me = next((v for v in b.values() if v[0] == 'ClientSoldierEntity'), None)
print('soldiers: %d' % len(b))
for e, (name, pos, fwd, player) in sorted(b.items(), key=lambda kv: math.dist(kv[1][1], me[1]) if me else 0):
    moved = math.dist(pos, a[e][1]) if e in a else -1
    d = math.dist(pos, me[1]) if me else 0
    yaw = math.degrees(math.atan2(fwd[0], fwd[2]))
    print('  0x%X  %-26s pos (%9.2f %8.2f %9.2f)  yaw %7.1f  dist %7.1f m  moved %5.2f m  %s' % (
        e, name, pos[0], pos[1], pos[2], yaw, d, moved, ('player 0x%X' % player) if player else ''))
