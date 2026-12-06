"""Exploration helper for the live game: read-only peeks through the plugin pipe."""
import sys, os, struct, json, time
sys.path.insert(0, os.path.join(os.getcwd(), 'tools', 'live'))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bf6live
import exe as X
PID = int(os.environ['BF6PID']) if os.environ.get('BF6PID') else bf6live.find_game_pid()
P = bf6live.Plugin(PID)
def rd(a, n):
    try: return P.read(a, n)
    except Exception: return None
def u64(a):
    b = rd(a, 8)
    return struct.unpack('<Q', b)[0] if b else None
def ci_name(ci):
    """Name of the class a ClassInfo object (in .data) describes."""
    if X.sec(ci) != '.data': return None
    r = X.ci_record(ci)
    if not r: return None
    return X.rec_name.get(r, 'rec_%X' % r)
_vt = {}
def vt_name(vt):
    if vt in _vt: return _vt[vt]
    n = None
    if X.sec(vt) == '.rdata':
        f0 = X.q(vt)
        if X.sec(f0) in ('.text', 'ctr'):
            t = X.getter_target(f0)
            if t: n = ci_name(t)
            if n is None: n = 'vt_%X' % vt
    _vt[vt] = n
    return n
def what(p, deep=True):
    """A short description of what a pointer-sized value points at."""
    if p is None or p < 0x10000 or p > 0x7FFFFFFFFFFF: return ''
    s = X.sec(p)
    if s:
        if s == '.data':
            n = ci_name(p)
            if n: return 'ClassInfo<%s>' % n
        if s == '.rdata':
            n = vt_name(p)
            if n: return 'vtable<%s>' % n
        return s
    if not deep: return 'heap?'
    b = rd(p, 16)
    if not b: return ''
    v0, v1 = struct.unpack('<QQ', b)
    n = vt_name(v0) if X.sec(v0) == '.rdata' else None
    if n:
        if X.q(v0) == X.GETTYPE_FROM_INSTANCE:
            c = ci_name(v1)
            if c: return 'obj<%s>' % c
        return 'obj<%s>' % n
    return 'heap'
def dump(a, n=0x100, deep=True):
    b = rd(a, n)
    if b is None:
        print('  unreadable 0x%X' % a); return
    for o in range(0, len(b) - 7, 8):
        v = struct.unpack_from('<Q', b, o)[0]
        f0, f1 = struct.unpack_from('<ff', b, o)
        fl = ''
        for f in (f0, f1):
            fl += ('%12.4f' % f) if (f == 0 or 1e-4 < abs(f) < 1e7) else '           .'
        print('  +0x%03X  %016X %s  %s' % (o, v, fl, what(v, deep)))
def find_ptr(v, limit=256, kind='rw'):
    return P.find(struct.pack('<Q', v), limit, 8, kind)
