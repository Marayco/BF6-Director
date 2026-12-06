"""Exploration: list things inside an object that look like transforms (three unit, mutually orthogonal rows followed by a translation)."""
import sys, struct, math
from lv import *
def mats(a, n, quiet=False):
    b = rd(a, n)
    out = []
    if not b: return out
    for o in range(0, n - 0x3F, 4):
        f = struct.unpack_from('<16f', b, o)
        r = [f[0:3], f[4:7], f[8:11]]
        try:
            if any(math.isnan(x) or abs(x) > 1.01 for row in r for x in row): continue
            if any(abs(sum(x * x for x in row) - 1) > 1e-3 for row in r): continue
            dot = lambda p, q: sum(x * y for x, y in zip(p, q))
            if abs(dot(r[0], r[1])) > 1e-3 or abs(dot(r[0], r[2])) > 1e-3 or abs(dot(r[1], r[2])) > 1e-3: continue
            t = f[12:15]
            if any(math.isnan(x) or abs(x) > 1e6 for x in t): continue
        except Exception: continue
        ident = all(abs(r[i][j] - (1 if i == j else 0)) < 1e-6 for i in range(3) for j in range(3))
        out.append((o, r, t, ident))
    return out
if __name__ == '__main__':
    a = int(sys.argv[1], 16); n = int(sys.argv[2], 16)
    print('0x%X %s' % (a, what(a)))
    for o, r, t, ident in mats(a, n):
        yaw = math.degrees(math.atan2(r[2][0], r[2][2])); pitch = math.degrees(math.asin(max(-1, min(1, r[2][1]))))
        print('  +0x%04X  pos (%10.3f %10.3f %10.3f)  fwd (%6.3f %6.3f %6.3f) yaw %7.2f pitch %6.2f%s' % (o, t[0], t[1], t[2], r[2][0], r[2][1], r[2][2], yaw, pitch, '  identity' if ident else ''))
