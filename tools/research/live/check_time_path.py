"""Exploration: the plugin's time control and camera path against the running game.

  check_time_path.py time     freeze, measure, resume, measure
  check_time_path.py path     free camera on, a three-key path played and sampled, free camera off
  check_time_path.py frozen   free camera on, world frozen, camera moved, everything put back

Everything it changes it puts back (time resumed, path cleared, free camera off), also when a
step fails. It changes what is on the screen of whoever is playing: say so first.
"""
import struct
import sys
import time

from lv import *
from timescale import measure

ROOT = 0x14986C4F8


def cmd(line):
    return P.command(line)


def camera_position():
    """The free camera's position as the game holds it."""
    game_view = u64(u64(ROOT) + 0xB0)
    camera = u64(game_view + 0xC8)
    return struct.unpack('<3f', rd(camera + 0x180 + 0x30, 12))


def check_time():
    print('running ', measure(3.0))
    try:
        print(cmd('time freeze'))
        time.sleep(0.3)
        print('frozen  ', measure(3.0))
        print(cmd('time scale 0.25'))
        time.sleep(0.3)
        print('quarter ', measure(3.0))
    finally:
        print(cmd('time restore'))
    time.sleep(0.3)
    print('restored', measure(3.0))


def check_path():
    print(cmd('freecam on'))
    try:
        s = cmd('fly state')
        x, y, z = s['x'], s['y'], s['z']
        print('start (%.2f, %.2f, %.2f) fov %.1f' % (x, y, z, s['fov']))
        cmd('path clear')
        cmd('path add')
        cmd('fly to %f %f %f' % (x + 2.0, y + 1.5, z))
        cmd('path add')
        cmd('fly to %f %f %f' % (x + 2.0, y + 1.5, z + 3.0))
        print(cmd('path add'))
        print(cmd('path seconds 1.5'))
        print(cmd('path play'))
        for _ in range(8):
            time.sleep(0.4)
            p = cmd('path state')
            cx, cy, cz = camera_position()
            print('  t=%.2f playing=%s  game holds (%.2f, %.2f, %.2f)  offset (%.2f, %.2f, %.2f)' % (
                p['time'], p['playing'], cx, cy, cz, cx - x, cy - y, cz - z))
            if not p['playing']:
                break
        cx, cy, cz = camera_position()
        print('ended at offset (%.3f, %.3f, %.3f); the last key is (2.0, 1.5, 3.0)' % (cx - x, cy - y, cz - z))
    finally:
        print(cmd('path clear'))
        print(cmd('freecam off'))


def check_frozen():
    print(cmd('freecam on'))
    try:
        s = cmd('fly state')
        x, y, z = s['x'], s['y'], s['z']
        print(cmd('time freeze'))
        time.sleep(0.3)
        cmd('fly to %f %f %f' % (x, y + 3.0, z))
        time.sleep(0.3)
        cx, cy, cz = camera_position()
        print('frozen, camera moved by command: game holds offset (%.2f, %.2f, %.2f)' % (cx - x, cy - y, cz - z))
        print('frozen  ', measure(2.0))
        cmd('fly to %f %f %f' % (x, y, z))
    finally:
        print(cmd('time restore'))
        print(cmd('freecam off'))


if __name__ == '__main__':
    {'time': check_time, 'path': check_path, 'frozen': check_frozen}[sys.argv[1] if len(sys.argv) > 1 else 'time']()
