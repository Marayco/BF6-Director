"""Exploration helper: the executable copy as addressable memory, plus the type map."""
import json, struct, collections, os
ROOT = os.getcwd()
BASE = 0x140000000
exe = open(os.path.join(ROOT, 're', 'bf6_sp_1.0.387.51411.exe'), 'rb').read()
_pe = struct.unpack_from('<I', exe, 0x3C)[0]
_nsec = struct.unpack_from('<H', exe, _pe + 6)[0]
_opt = struct.unpack_from('<H', exe, _pe + 20)[0]
secs = []
for i in range(_nsec):
    o = _pe + 24 + _opt + i * 40
    name = exe[o:o+8].rstrip(b'\0').decode()
    vsize, rva, rsize, raw = struct.unpack_from('<IIII', exe, o + 8)
    secs.append((name, BASE + rva, vsize, raw, rsize))
SEC = {s[0]: (s[1], s[1] + s[2]) for s in secs}
def off(va):
    for name, start, vsize, raw, rsize in secs:
        if start <= va < start + max(vsize, rsize):
            d = va - start
            return raw + d if d < rsize else None
    return None
def sec(va):
    for name, start, vsize, raw, rsize in secs:
        if start <= va < start + vsize: return name
    return None
def q(va):
    o = off(va)
    return struct.unpack_from('<Q', exe, o)[0] if o is not None else 0
def code(va, n=16):
    o = off(va)
    return exe[o:o+n] if o is not None else b''
typemap = json.load(open(os.path.join(ROOT, 're', 'typemap.json'), encoding='utf-8'))
# A class has two records: the class itself and a small (8-byte) reference type. Prefer the big one.
rec_name = {}
rec_info = {}
for t in typemap:
    r = int(t['record'], 16)
    rec_name[r] = t['name']
    rec_info[r] = t
def class_of_classinfo(ci):
    """ClassInfo object in .data -> (record, name or None)."""
    r = q(ci)
    if sec(r) != 'typeinfo': return None, None
    return r, rec_name.get(r)
def getter_target(fn):
    b = code(fn, 8)
    if len(b) == 8 and b[:3] == b'\x48\x8d\x05' and b[7] == 0xC3:
        return fn + 7 + struct.unpack_from('<i', b, 3)[0]
    return None
GETTYPE_FROM_INSTANCE = 0x140506DE0   # mov rax,[rcx+8]; ret
def vtable_class(vt, max_slots=48):
    """(kind, record, name): kind 'static' when a slot returns a fixed ClassInfo, 'instance' when
    slot 0 reads it from the object (+8), '' when neither."""
    kind = ''
    for slot in range(max_slots):
        fn = q(vt + slot * 8)
        if sec(fn) not in ('.text', 'ctr'): break
        if slot == 0 and fn == GETTYPE_FROM_INSTANCE: kind = 'instance'
        tgt = getter_target(fn)
        if tgt is not None and sec(tgt) == '.data':
            r, n = class_of_classinfo(tgt)
            if r: return 'static', r, n, slot
    return kind, None, None, -1

# ClassInfo -> record as read from the running game (many class infos are only filled in at start-up).
live_ci = {}
_lp = os.path.join(ROOT, 'build', 'live', 'census-typed-01.json')
if os.path.exists(_lp):
    for k, v in json.load(open(_lp))['records'].items():
        live_ci[int(k, 16)] = int(v, 16)
def ci_record(ci):
    r = live_ci.get(ci)
    if r: return r
    r = q(ci)
    return r if sec(r) == 'typeinfo' else None
def class_of_classinfo(ci):
    r = ci_record(ci)
    if not r: return None, None
    return r, rec_name.get(r)
