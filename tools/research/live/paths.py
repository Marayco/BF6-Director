"""Exploration: pointer paths from the image's static data to given objects (breadth first, bounded)."""
import sys, time, struct
from lv import *
WINDOW = int(os.environ.get('WINDOW', '0x400'), 16)
DEPTH = int(os.environ.get('DEPTH', '3'))
CAP = int(os.environ.get('CAP', '250000'))
targets = {}
for arg in sys.argv[1:]:
    a, _, size = arg.partition(':')
    targets[int(a, 16)] = int(size, 16) if size else 8
def hit(v):
    for t, size in targets.items():
        if t <= v < t + size: return t
    return None
lo, hi = X.SEC['.data']
blob = bytearray()
a = lo
while a < hi:
    n = min(1 << 20, hi - a); b = rd(a, n); blob += b if b else bytes(n); a += n
def heapish(v): return 0x100000 <= v < 0x7FFFFFFFFFFF and (v & 7) == 0 and not (0x140000000 <= v < 0x14B277000)
parent = {}      # object address -> (parent address or static slot, offset)
level = []
found = []
for i, v in enumerate(struct.unpack_from('<%dQ' % (len(blob) // 8), blob, 0)):
    if heapish(v):
        t = hit(v)
        if t is not None: found.append((lo + i * 8, v))
        if v not in parent:
            parent[v] = (None, lo + i * 8); level.append(v)
def chain(obj):
    parts = []
    while True:
        p, off = parent[obj]
        if p is None:
            parts.append('[0x%X]' % off); break
        parts.append('+0x%X' % off); obj = p
    return ' '.join(reversed(parts))
for slot, v in found: print('depth 0: static 0x%X -> 0x%X %s' % (slot, v, what(v)))
seen_paths = 0
t0 = time.time()
for depth in range(1, DEPTH + 1):
    nxt = []
    for obj in level:
        b = rd(obj, WINDOW)
        if not b: continue
        for o in range(0, len(b) - 7, 8):
            v = struct.unpack_from('<Q', b, o)[0]
            if not heapish(v): continue
            t = hit(v)
            if t is not None and seen_paths < 60:
                seen_paths += 1
                print('depth %d: %s +0x%X -> 0x%X (%s%s)   via %s' % (depth, chain(obj), o, v, what(t), '' if v == t else '+0x%X' % (v - t), what(obj)))
            if v not in parent and len(parent) < CAP:
                parent[v] = (obj, o); nxt.append(v)
    print('  depth %d done: %d objects read, %d new, %.1f s' % (depth, len(level), len(nxt), time.time() - t0))
    level = nxt
    if not level: break
