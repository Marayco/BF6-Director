"""The mission's beat flow, read and held by hand (research; the plugin's own switch is `flow`).

    py -3 -I tools/research/live/beat_flow.py <pid> state | hold | release | watch [seconds] | beats

The campaign's script (cinematics, objectives, waves, what a trigger starts) is one beat flow, owned by
the ServerBeatDirectorEntity at [0x1498564A0] (table 0x148713248, root flow at +0x60). The game's update
pass calls slot 1 of the part at director+0x50 (table 0x148713378: 0x14214E9D0) each tick, and that
returns at once unless bit 3 of the flags byte at director+0x28 is set; with it set it goes on into
0x1421490A0, which creates the root flow when there is none, starts the beats whose conditions hold
(0x14213D490) and updates the running ones (0x14213D200; the running beats are the pointers from
[0x14999A1A0] to [0x14999A1A8]). The director's start sets the bit (|= 0x1008), its takedown clears it
without asking for it. So with the bit cleared the flow is not run: nothing starts, nothing goes on.

Measured 2026-12-15: a running beat's update (slot 20) went from 30 calls a second to none and back.
Never hold while the game loads a piece of the level ([0x149FC8058] not 0): a flow held one tick after
its start, with a sub-level still loading, took the game down 7 s later.
"""
import os
import struct
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "live"))
from bf6live import Plugin  # noqa: E402

DIRECTOR_AT = 0x1498564A0
DIRECTOR_TABLE = 0x148713248
FLAGS = 0x28
UPDATES = 0x08
ROOT_FLOW = 0x60
RUNNING_BEGIN = 0x14999A1A0
RUNNING_END = 0x14999A1A8
LOADING = 0x149FC8058
SUBLEVEL_BEAT = 0x148713980

p = Plugin(int(sys.argv[1]))
verb = sys.argv[2] if len(sys.argv) > 2 else "state"


def director():
    """The beat director's address, or 0 and why not."""
    at = p.u64(DIRECTOR_AT)
    if not at:
        return 0, "no beat director"
    if p.u64(at) != DIRECTOR_TABLE:
        return 0, f"[{DIRECTOR_AT:#x}] = {at:#x} is no beat director"
    return at, ""


def running():
    begin, end = p.u64(RUNNING_BEGIN), p.u64(RUNNING_END)
    if not begin or end < begin or end - begin > 8 * 4096:
        return []
    raw = p.read(begin, end - begin) if end > begin else b""
    return list(struct.unpack(f"<{len(raw) // 8}Q", raw))


def describe(beat):
    table = p.u64(beat)
    state = p.u32(beat + 0x50)
    name = ""
    if table == SUBLEVEL_BEAT:
        try:
            name = p.cstr(p.u64(beat + 0x1660), 120).rsplit("/", 1)[-1]
        except Exception:  # noqa: BLE001
            name = "?"
    return table, state, name


def show():
    at, why = director()
    if not at:
        print("flow:", why)
        return 0
    flags = p.read(at + FLAGS, 1)[0]
    print(f"director {at:#x} flags {flags:#04x} root flow {p.u64(at + ROOT_FLOW):#x} running beats {len(running())} "
          f"loading {p.u32(LOADING)}" + ("" if flags & UPDATES else "  HELD"))
    return at


def set_updates(at, on):
    flags = p.read(at + FLAGS, 1)[0]
    p.command(f"wb {at + FLAGS:#x} {(flags | UPDATES) if on else (flags & ~UPDATES):#x}")


if verb == "state":
    show()
elif verb == "beats":
    show()
    for beat in running():
        table, state, name = describe(beat)
        print(f"  {beat:#x} table {table:#x} state {state} {name}")
elif verb == "hold":
    at = show()
    if at and p.u32(LOADING):
        print("not held: the game is loading a piece of the level")
    elif at:
        set_updates(at, False)
        show()
elif verb == "release":
    at = show()
    if at:
        set_updates(at, True)
        show()
elif verb == "watch":
    seconds = float(sys.argv[3]) if len(sys.argv) > 3 else 30.0
    before = None
    until = time.time() + seconds
    while time.time() < until:
        at, why = director()
        beats = running()
        loading = p.u32(LOADING)
        now = (at, tuple(beats), tuple(p.u32(b + 0x50) for b in beats), loading)
        if now != before:
            stamp = time.strftime("%H:%M:%S")
            if before is None or now[0] != before[0]:
                print(stamp, "director", hex(at) if at else why)
            if before is None or loading != before[3]:
                print(stamp, "loading", loading)
            old = set(before[1]) if before else set()
            for beat in beats:
                if beat not in old:
                    table, state, name = describe(beat)
                    print(stamp, f"+ {beat:#x} table {table:#x} state {state} {name}")
            for beat in old - set(beats):
                print(stamp, f"- {beat:#x}")
            if before and now[1] == before[1] and now[2] != before[2]:
                print(stamp, "states", now[2])
            before = now
        time.sleep(0.25)
    show()
else:
    sys.exit(__doc__)
