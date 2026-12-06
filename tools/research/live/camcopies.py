"""Exploration: who else holds the free camera's position?

NPCs look at the free camera, so something tells them the player's eyes are there. This
parks the free camera at a position no other object has, searches writable memory for those
twelve bytes, moves the camera and looks again, and then does the same with the world
frozen. A copy that follows the camera is fed from it every frame.

  camcopies.py [dx dy dz]     offset of the parking spot from where the camera starts

It switches the free camera on and off and freezes the world for a moment: it changes what
is on the screen of whoever is playing. Everything is put back at the end.
"""
import struct
import sys
import time

from lv import *

ROOT = 0x14986C4F8


def camera():
    return u64(u64(u64(ROOT) + 0xB0) + 0xC8)


def position_bytes():
    return rd(camera() + 0x1B0, 12)


def find_all(needle):
    reply = P.command('find %s 2048 4 rw' % needle.hex())
    return [int(h, 16) for h in reply['hits']], reply['complete']


def owner(hit):
    """The nearest thing before `hit` that looks like the start of an object, and its class."""
    span = 0x1000
    start = (hit & ~7) - span
    block = rd(start, span + 8)
    if not block:
        return None, None, None
    for o in range(span, -1, -8):
        v = struct.unpack_from('<Q', block, o)[0]
        if X.sec(v) == '.rdata':
            name = vt_name(v)
            if name and not name.startswith('vt_'):
                return start + o, name, hit - (start + o)
    return None, None, None


def park(x, y, z):
    P.command('fly to %f %f %f' % (x, y, z))
    time.sleep(1.0)
    return position_bytes()


if __name__ == '__main__':
    offset = [float(v) for v in sys.argv[1:4]] if len(sys.argv) >= 4 else [3.25, 2.5, -1.75]
    print(P.command('freecam on'))
    try:
        time.sleep(0.5)
        s = P.command('fly state')
        x, y, z = s['x'] + offset[0], s['y'] + offset[1], s['z'] + offset[2]
        first = park(x, y, z)
        hits, complete = find_all(first)
        print('parked at (%.3f, %.3f, %.3f): %d copies (search complete: %s)' % (x, y, z, len(hits), complete))

        second = park(x + 1.5, y + 0.75, z + 2.25)
        following = [h for h in hits if rd(h, 12) == second]
        stale = [h for h in hits if h not in following]
        print('after a move: %d follow the camera, %d kept the old position or changed otherwise' % (
            len(following), len(stale)))

        print(P.command('time freeze')['frozen'], '(world frozen)')
        time.sleep(0.5)
        third = park(x - 2.0, y + 1.25, z - 1.0)
        in_freeze = [h for h in following if rd(h, 12) == third]
        print('frozen, after a move: %d of the followers still follow' % len(in_freeze))
        print(P.command('time restore')['frozen'], '(world running)')

        print('--- followers (address, in freeze, owner + offset) ---')
        for h in following:
            base, name, off = owner(h)
            print('  0x%X  %s  %s' % (h, 'follows frozen' if h in in_freeze else 'HOLDS frozen ',
                                    ('%s 0x%X +0x%X' % (name, base, off)) if name else '?'))
        print('--- not following (first 24) ---')
        for h in stale[:24]:
            base, name, off = owner(h)
            now = rd(h, 12)
            where = struct.unpack('<3f', now) if now else None
            print('  0x%X  %s  now %s' % (h, ('%s 0x%X +0x%X' % (name, base, off)) if name else '?',
                                        ('(%.2f, %.2f, %.2f)' % where) if where else 'unreadable'))
    finally:
        print(P.command('time restore')['held'], '(time held by the plugin)')
        print(P.command('freecam off'))
