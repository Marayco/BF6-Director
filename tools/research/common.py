import mmap, struct
class PE:
    def __init__(self, path):
        self.f = open(path, 'rb'); self.m = mmap.mmap(self.f.fileno(), 0, access=mmap.ACCESS_READ); m = self.m
        pe = struct.unpack_from('<I', m, 0x3c)[0]; nsec = struct.unpack_from('<H', m, pe+6)[0]; optsz = struct.unpack_from('<H', m, pe+20)[0]
        opt = pe+24; self.base = struct.unpack_from('<Q', m, opt+24)[0]; self.secs = {}
        for i in range(nsec):
            o = opt+optsz+i*40; name = m[o:o+8].rstrip(b'\0').decode('latin1'); vs, va, rs, ro = struct.unpack_from('<IIII', m, o+8)
            self.secs[name] = (va, vs, ro, rs)
        self.lo = self.base; self.hi = self.base + max(va+vs for va,vs,ro,rs in self.secs.values())
    def va2off(self, v):
        r = v-self.base
        for n,(va,vs,ro,rs) in self.secs.items():
            if va <= r < va+rs: return ro+(r-va)
        return None
    def off2va(self, o):
        for n,(va,vs,ro,rs) in self.secs.items():
            if ro <= o < ro+rs: return self.base+va+(o-ro)
        return None
    def secof(self, v):
        r = v-self.base
        for n,(va,vs,ro,rs) in self.secs.items():
            if va <= r < va+max(vs,rs): return n
        return None
    def q(self, v):
        o = self.va2off(v); return struct.unpack_from('<Q', self.m, o)[0] if o is not None else None
    def d(self, v):
        o = self.va2off(v); return struct.unpack_from('<I', self.m, o)[0] if o is not None else None
    def cstr(self, v, mx=120):
        o = self.va2off(v)
        if o is None: return None
        e = self.m.find(b'\0', o, o+mx)
        if e == -1 or e == o: return None
        s = self.m[o:e]
        return s.decode('latin1') if all(32 <= c < 127 for c in s) else None
    def isptr(self, q): return self.lo <= q < self.hi
    def dump(self, v, n, title=''):
        print(f"---- {title} va {v:#x} ({self.secof(v)})")
        for i in range(n):
            x = self.q(v+i*8)
            if x is None: print(f"  +{i*8:04x} <no file data>"); continue
            ann = ''
            if self.isptr(x):
                s = self.cstr(x); ann = f"-> {self.secof(x)}" + (f' "{s}"' if s else '')
            print(f"  +{i*8:04x} {x:016x} {ann}")
