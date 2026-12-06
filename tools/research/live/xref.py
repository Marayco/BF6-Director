"""Exploration: code locations whose rip-relative operand resolves to one of the given addresses (static, from the exe copy)."""
import sys, os, struct
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import exe as X
targets = [int(a, 16) for a in sys.argv[1:]]
for name, start, vsize, raw, rsize in X.secs:
    if name not in ('.text', 'ctr'): continue
    blob = np.frombuffer(X.exe, dtype=np.uint8, count=rsize, offset=raw)
    for k in range(4):
        n = (rsize - k) // 4
        arr = np.frombuffer(X.exe, dtype='<i4', count=n, offset=raw + k).astype(np.int64)
        pos = start + k + 4 * np.arange(n, dtype=np.int64)
        res = pos + 4 + arr
        for t in targets:
            for i in np.nonzero(res == t)[0]:
                p = int(pos[i])            # address of the rel32
                o = raw + (p - start)
                ctx = X.exe[o - 3:o + 12]
                print('0x%X -> 0x%X  %s  bytes %s | %s' % (p - 3, t, name, X.exe[o - 3:o].hex(), X.exe[o:o + 12].hex()))
