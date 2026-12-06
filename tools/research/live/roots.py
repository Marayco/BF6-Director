"""Exploration: static roots. Every slot of the image's .data that points at a heap object whose class can be named."""
import sys, time, struct
from lv import *
lo, hi = X.SEC['.data']
t0 = time.time()
blob = bytearray()
a = lo
while a < hi:
    n = min(1 << 20, hi - a)
    b = rd(a, n)
    blob += b if b else bytes(n)
    a += n
print('.data read: %d bytes in %.1f s' % (len(blob), time.time() - t0))
vals = struct.unpack_from('<%dQ' % (len(blob) // 8), blob, 0)
cands = {}
for i, v in enumerate(vals):
    if 0x100000 <= v < 0x7FFFFFFFFFFF and (v & 7) == 0 and not (0x140000000 <= v < 0x14B277000):
        cands.setdefault(v, []).append(lo + i * 8)
print('distinct heap-looking pointers in .data: %d' % len(cands))
t0 = time.time()
out = []
for k, (v, slots) in enumerate(sorted(cands.items())):
    w = what(v)
    if w.startswith('obj<') and not w.startswith('obj<vt_'):
        out.append((slots[0], v, w, len(slots)))
print('pointees read in %.1f s; named objects: %d' % (time.time() - t0, len(out)))
out.sort()
with open(sys.argv[1], 'w', encoding='utf-8') as f:
    for slot, v, w, n in out:
        f.write('0x%X  ->  0x%X  %s%s\n' % (slot, v, w, ('  (x%d)' % n) if n > 1 else ''))
