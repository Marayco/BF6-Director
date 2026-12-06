"""Exploration: read an object twice and show the float slots that changed, plus slots that look like positions/rotations."""
import sys, time, struct, math
from lv import *
a = int(sys.argv[1], 16); n = int(sys.argv[2], 16); wait = float(sys.argv[3]) if len(sys.argv) > 3 else 3.0
b1 = rd(a, n); time.sleep(wait); b2 = rd(a, n)
if not b1 or not b2: print('unreadable'); sys.exit()
changed = 0
for o in range(0, n - 3, 4):
    f1 = struct.unpack_from('<f', b1, o)[0]; f2 = struct.unpack_from('<f', b2, o)[0]
    i1 = struct.unpack_from('<I', b1, o)[0]; i2 = struct.unpack_from('<I', b2, o)[0]
    if i1 != i2:
        changed += 1
        ok = all((f == 0 or 1e-6 < abs(f) < 1e7) and not math.isnan(f) for f in (f1, f2))
        if changed <= 400:
            print('  +0x%04X  %s' % (o, ('%12.5f -> %12.5f' % (f1, f2)) if ok else ('%08X -> %08X' % (i1, i2))))
print('changed 4-byte slots: %d of %d' % (changed, n // 4))
