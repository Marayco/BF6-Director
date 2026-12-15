"""Live check that a vehicle on a drive or a flight is drawn where the film has it while the playhead
is scrubbed (core/drawn_pose.h, plugin/drawn_pins.cpp), and that a blast follows a drag of the ruler
(core/vehicle_cue.h SettledBlastAge).

Usage: py -3 tools/live/t_scrublag.py <pid> <from frame> <to frame> [cue frame]
  The film in the game needs a vehicle on a flight or a drive between the two frames. Checks:
    pinned    `vehicle pin state`: at least one pin, the game's calls held, none refused
    given     the game's calls go on with the film's pose while the playhead moves
    turn      where the game's own copy has caught up, its axes are the pin's (`turn_off` under 0.05)
    hidden    the game's own copy was behind during a fast scrub (the lag the pin hides), in metres
    picture   the frame saved 0.12 s after a fast scrub (12 frames every 33 ms) is the frame saved 3 s later (`frame save`, the
              game's own frames; under 1.5 % of the pixels differ: the world runs for a moment after a scrub,
              so leaves and reflections differ by about 0.7 %)
    off       with `vehicle pin off` the same scrub leaves the picture behind (more than twice as many differ);
              only where the film holds the world while it stands, else skipped
  With a cue frame (an Explode cue of the film's):
    blast     dragged slowly past the cue (`film playhead <frame> drag`) the vehicle is a wreck at once
    held      dragged back before the cue it stays a wreck while the drag lasts
    back      let go there, it is whole again within 12 s
Leaves the playhead at <from frame> and the pins on. Exits 1 when a check fails."""
import os
import struct
import sys
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bf6live import Plugin  # noqa: E402

if len(sys.argv) < 4:
    print(__doc__)
    sys.exit(2)
PID, LOW, HIGH = int(sys.argv[1]), int(sys.argv[2]), int(sys.argv[3])
CUE = int(sys.argv[4]) if len(sys.argv) > 4 else -1
p = Plugin(PID)
fails = []


def check(name, ok, detail=""):
    print(("PASS " if ok else "FAIL ") + name + (f"  ({detail})" if detail else ""), flush=True)
    if not ok:
        fails.append(name)


def pixels(path):
    """The rows of an 8-bit RGB or RGBA PNG without interlacing, unfiltered."""
    data = open(path, "rb").read()
    at, chunks, head = 8, b"", None
    while at < len(data):
        size, kind = struct.unpack(">I4s", data[at:at + 8])
        body = data[at + 8:at + 8 + size]
        if kind == b"IHDR":
            head = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            chunks += body
        at += 12 + size
    width, height, depth, colour = head[0], head[1], head[2], head[3]
    step = {2: 3, 6: 4}[colour] * (depth // 8)
    raw = zlib.decompress(chunks)
    stride = width * step
    rows, before = [], bytearray(stride)
    for y in range(height):
        kind = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for x in range(stride):
            left = line[x - step] if x >= step else 0
            up = before[x]
            corner = before[x - step] if x >= step else 0
            if kind == 1:
                line[x] = (line[x] + left) & 255
            elif kind == 2:
                line[x] = (line[x] + up) & 255
            elif kind == 3:
                line[x] = (line[x] + ((left + up) >> 1)) & 255
            elif kind == 4:
                guess = left + up - corner
                a, b, c = abs(guess - left), abs(guess - up), abs(guess - corner)
                line[x] = (line[x] + (left if a <= b and a <= c else up if b <= c else corner)) & 255
        rows.append(bytes(line))
        before = line
    return width, height, step, rows


def apart(a, b):
    """The share of pixels with a channel more than 25 of 255 apart, on every third pixel."""
    wa, ha, sa, ra = pixels(a)
    wb, hb, sb, rb = pixels(b)
    if (wa, ha, sa) != (wb, hb, sb):
        return 1.0
    off = seen = 0
    for y in range(0, ha, 3):
        la, lb = ra[y], rb[y]
        for x in range(0, wa * sa, sa * 3):
            seen += 1
            if abs(la[x] - lb[x]) > 25 or abs(la[x + 1] - lb[x + 1]) > 25 or abs(la[x + 2] - lb[x + 2]) > 25:
                off += 1
    return off / max(1, seen)


def scrub(a, b, step, drag=False):
    way = step if b >= a else -step
    for frame in range(a, b + way, way):
        p.command(f"film playhead {frame}" + (" drag" if drag else ""))
        time.sleep(0.033)   # a hand's pace: the pipe alone would do the whole scrub within one tick of the game's


def saved(name):
    return p.command(f"frame save {name}")["path"]


def scrubbed_picture(tag):
    p.command(f"film playhead {LOW}")
    time.sleep(3)
    scrub(LOW, HIGH, 12)
    time.sleep(0.12)   # three ticks of the game's: what a person sees as the scrub ends
    first = saved(f"lag-{tag}-at-once")
    time.sleep(3)
    return apart(first, saved(f"lag-{tag}-settled"))


p.command("vehicle pin on")
p.command(f"film playhead {LOW}")
time.sleep(4)
state = p.command("vehicle pin state")
check("pinned", state["pins"] >= 1 and state["holding"] and state["refused"] == 0,
      f"pins {state['pins']}, refused {state['refused']}, note '{state['note']}'")
given = state["given"]
scrub(LOW, HIGH, 12)
state = p.command("vehicle pin state")
check("given", state["given"] > given, f"{state['given'] - given} calls")
check("turn", state["turn_off"] < 0.05, f"{state['turn_off']:.4f}")
check("hidden", state["behind"] > 0.5, f"the game's own copy was {state['behind']:.1f} m behind")
on = scrubbed_picture("on")
check("picture", on < 0.015, f"{on * 100:.2f} % of the pixels differ")
p.command("vehicle pin off")
time.sleep(0.5)
off = scrubbed_picture("off")
p.command("vehicle pin on")
# Only a film that holds the world while it stands (a flight, a blast) leaves the game's own copy behind
# after a scrub: where the world runs on (a ground drive alone) that copy catches up within a tick.
if p.command("time state")["held"]:
    check("off", off > on * 2, f"{off * 100:.2f} % without the pins, {on * 100:.2f} % with them")
else:
    print(f"skip  off  (the world runs while this film stands: {off * 100:.2f} % without the pins, {on * 100:.2f} % with them)")

if CUE >= 0:
    def wreck():
        return any(v["wrecked"] for v in p.command("vehicle state")["held"])

    p.command(f"film playhead {CUE - 20}")
    end = time.perf_counter() + 15
    while wreck() and time.perf_counter() < end:
        time.sleep(0.5)
    time.sleep(1)
    scrub(CUE - 20, CUE + 6, 1, drag=True)
    end = time.perf_counter() + 1.0
    blown = False
    while time.perf_counter() < end and not blown:
        p.command(f"film playhead {CUE + 6} drag")
        blown = wreck()
    check("blast", blown)
    held = True
    for frame in range(CUE + 5, CUE - 11, -1):
        p.command(f"film playhead {frame} drag")
        held = held and wreck()
        time.sleep(0.03)
    check("held", held)
    end = time.perf_counter() + 12
    while wreck() and time.perf_counter() < end:
        time.sleep(0.25)
    check("back", not wreck())

p.command(f"film playhead {LOW}")
print("ALL PASSED" if not fails else "FAILED: " + ", ".join(fails))
sys.exit(1 if fails else 0)
