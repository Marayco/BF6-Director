"""Free camera, live: the state of the GameView and its FreeCamera, and the switch.

  freecam.py state                    what the GameView and the FreeCamera hold now
  freecam.py survey [seconds]         table probes on the camera objects; which slots the game
                                      calls, how often and from which thread
  freecam.py on <object> <slot>       GameView::setMode(1) at that slot (free camera)
  freecam.py off <object> <slot>      GameView::setMode(2) at that slot (game camera)
  freecam.py clear                    take every table probe off
  freecam.py raw <command>            one plugin command

A hook on the code cannot be placed in this game (no free memory within reach of it), so
the safe point is a slot of an object's function table that the game calls every frame.

Untested exploration script (see README.md).
"""
import struct, sys
import lv

ROOT = 0x14986C4F8
GAMEVIEW_VT = 0x1485B6628
FREECAMERA_VT = 0x14885EB20


def f32s(a, n):
    b = lv.rd(a, 4 * n)
    return struct.unpack('<%df' % n, b) if b else None


def u32(a):
    b = lv.rd(a, 4)
    return struct.unpack('<I', b)[0] if b else None


def u8(a):
    b = lv.rd(a, 1)
    return b[0] if b else None


def gameview():
    root = lv.u64(ROOT)
    return lv.u64(root + 0xB0) if root else None


def transform(a):
    m = f32s(a, 16)
    if not m:
        return 'unreadable'
    rows = ['(%8.3f %8.3f %8.3f)' % m[i * 4:i * 4 + 3] for i in range(4)]
    return 'x%s y%s z%s  pos%s' % tuple(rows)


def state():
    gv = gameview()
    print('GameView      0x%X  vtable 0x%X %s' % (gv, lv.u64(gv), 'ok' if lv.u64(gv) == GAMEVIEW_VT else 'UNEXPECTED'))
    print('  mode        %s   (2 game, 1 free, 0 none)' % u32(gv + 0x08))
    print('  fov +0x18   %s' % (f32s(gv + 0x18, 1) or ('?',))[0])
    print('  +0xC0       0x%X %s' % (lv.u64(gv + 0xC0), lv.what(lv.u64(gv + 0xC0))))
    fc = lv.u64(gv + 0xC8)
    print('  +0xC8       0x%X %s' % (fc, lv.what(fc)))
    print('  +0xD4 prio  %s' % u32(gv + 0xD4))
    print('  placed      mode0=%s mode1=%s mode2=%s  gate +0xDB=%s' % (u8(gv + 0xD8), u8(gv + 0xD9), u8(gv + 0xDA), u8(gv + 0xDB)))
    print('  +0xE8       0x%X %s' % (lv.u64(gv + 0xE8), lv.what(lv.u64(gv + 0xE8))))
    print('  +0x100      0x%X %s' % (lv.u64(gv + 0x100), lv.what(lv.u64(gv + 0x100))))
    print('FreeCamera    0x%X  vtable 0x%X %s' % (fc, lv.u64(fc), 'ok' if lv.u64(fc) == FREECAMERA_VT else 'UNEXPECTED'))
    print('  transform   %s' % transform(fc + 0x180))
    print('  active      +0x1C0=%s +0x1C1=%s' % (u8(fc + 0x1C0), u8(fc + 0x1C1)))
    for off in (0x1C8, 0x1D0, 0x1D8):
        p = lv.u64(fc + off)
        en = u8(p + 0x52) if p else None
        print('  input +0x%X 0x%X %s enabled=%s' % (off, p or 0, lv.what(p), en))
    acc = f32s(fc + 0x1F0, 12)
    print('  +0x1F0..    %s' % ' '.join('%.3f' % v for v in acc))


SET_MODE = 0x143652D90
CAMERA_MANAGER = 0x149876348


def candidates():
    """Objects of the camera system that the game is likely to call every frame."""
    gv = gameview()
    out = [('GameView', gv), ('FreeCamera', lv.u64(gv + 0xC8))]
    for name, a in (('game camera source', lv.u64(gv + 0x100)), ('camera manager', lv.u64(CAMERA_MANAGER))):
        if a and lv.u64(a):
            out.append((name, a))
    return out


def survey(seconds=2.0):
    import time
    objects = candidates()
    for name, a in objects:
        try:
            r = lv.P.command('vprobe add 0x%X' % a)
            print('%-20s 0x%X  %s slots watched' % (name, a, r.get('slots')))
        except Exception as e:
            print('%-20s 0x%X  %s' % (name, a, e))
    first = {p['object']: {s['slot']: s['hits'] for s in p['passed']} for p in lv.P.command('vprobe list')['probes']}
    time.sleep(seconds)
    names = {('0x%X' % a): n for n, a in objects}
    for p in lv.P.command('vprobe list')['probes']:
        print('%s %s (table %s)' % (names.get(p['object'], '?'), p['object'], p['table']))
        for s in p['passed']:
            rate = (s['hits'] - first.get(p['object'], {}).get(s['slot'], 0)) / seconds
            print('   slot %3d  %s  %8d calls  %7.1f/s  thread %d' % (s['slot'], s['function'], s['hits'], rate, s['thread']))


def switch(obj, slot, mode):
    gv = gameview()
    print(lv.P.command('vcall 0x%X %d 0x%X 0x%X %d' % (obj, slot, SET_MODE, gv, mode)))
    state()


def clear():
    for p in lv.P.command('vprobe list')['probes']:
        print(lv.P.command('vprobe remove ' + p['object']))


def probes():
    reply = lv.P.command('probe list')
    for p in reply.get('probes', []):
        print(p)
    if not reply.get('probes'):
        print(reply)


if __name__ == '__main__':
    verb = sys.argv[1] if len(sys.argv) > 1 else 'state'
    if verb == 'state':
        state()
    elif verb == 'probes':
        probes()
    elif verb == 'survey':
        survey(float(sys.argv[2]) if len(sys.argv) > 2 else 2.0)
    elif verb in ('on', 'off'):
        switch(int(sys.argv[2], 16), int(sys.argv[3], 0), 1 if verb == 'on' else 2)
    elif verb == 'clear':
        clear()
    elif verb == 'raw':
        print(lv.P.command(' '.join(sys.argv[2:])))
