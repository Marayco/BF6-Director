"""Exploration: who points at an address. For each hit, say which object it sits in when that can be told."""
import sys, time
from lv import *
def owner(h, back=0x400):
    """Nearest preceding slot (within `back`) that starts an object with a known vtable."""
    b = rd(h - back, back)
    if not b: return ''
    for o in range(back - 8, -8, -8):
        v = struct.unpack_from('<Q', b, o)[0]
        if X.sec(v) == '.rdata':
            n = vt_name(v)
            if n and not n.startswith('vt_'): return '%s+0x%X' % (n, back - o)
    return ''
if __name__ == '__main__':
    for arg in sys.argv[1:]:
        v = int(arg, 16)
        t = time.time()
        hits = find_ptr(v)
        print('0x%X %s: %d hits in %.1f s' % (v, what(v), len(hits), time.time() - t))
        for h in hits:
            s = X.sec(h)
            print('   0x%X  %s' % (h, s if s else owner(h)))
