"""Exploration: the engine's own per-class instance lists. ClassInfo+0x78 heads an intrusive list whose node sits inside
each instance; node+0 is the next node, node+8 points back at whatever points at this node."""
import sys, time, struct, json
from lv import *
def walk(ci, cap=20000):
    out = []
    node = u64(ci + 0x78)
    back = ci + 0x78
    while node and len(out) < cap:
        b = rd(node, 16)
        if not b: break
        nxt, prev = struct.unpack('<QQ', b)
        ok = (prev == back)
        out.append((node, ok))
        back = node
        node = nxt
    return out
if __name__ == '__main__':
    t0 = time.time()
    rows = []
    for ci, rec in sorted(X.live_ci.items()):
        info = X.rec_info.get(rec)
        if not info or info['size'] <= 8: continue
        head = u64(ci + 0x78)
        if not head or X.sec(head): continue
        nodes = walk(ci)
        if not nodes or not nodes[0][1]: continue
        rows.append((len(nodes), info['name'], ci, info['size'], nodes))
    rows.sort(key=lambda r: (-r[0], r[1]))
    print('classes with a live instance list: %d; instances: %d; %.1f s' % (len(rows), sum(r[0] for r in rows), time.time() - t0))
    with open(sys.argv[1], 'w', encoding='utf-8') as f:
        for n, name, ci, size, nodes in rows:
            f.write('%6d  %-58s ci 0x%X size %-6d %s\n' % (n, name, ci, size, ' '.join('0x%X' % x[0] for x in nodes[:6])))
    json.dump({'0x%X' % ci: {'name': name, 'size': size, 'nodes': ['0x%X' % x[0] for x in nodes]} for n, name, ci, size, nodes in rows},
              open(sys.argv[1].replace('.txt', '.json'), 'w'))
    for n, name, ci, size, nodes in rows[:45]:
        print('%6d  %-52s size %-6d' % (n, name, size))
