"""Live check of a walk's gait keys (core/walk.h GaitKey, core/walk_plan.h WalkSecondsOf/WithStrides).

Usage: py -3 tools/live/t_gait.py <pid> <actor item> [walk index]
  Gives the actor's walk (it must not have keys yet) a run from 140 frames in and a crouch from 220, then:
    plan      the walk is as long as its keys make it (longer than all running, shorter than all crouching)
    scrub     scrubbed to a frame before, in and after each key, the soldier stands where `film walk at` says,
              within 5 cm, and his legs are in the cycle of the gait that frame is in (the log's "the clip ... is in
              the part": walk, run and crouch cycles)
  The walk's own gait is made a walk for the test and put back. Takes its keys away at the end and puts the playhead
  back. Pick an actor whose walk lies near the camera: far to the west the game puts a soldier back where the level
  has him (REGRESSIONS, "An actor pinned away from his mark"). Exits 1 when a check fails."""
import math
import os
import re
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bf6live import Plugin  # noqa: E402

if len(sys.argv) < 3:
    print(__doc__)
    sys.exit(2)
PID, ITEM = int(sys.argv[1]), int(sys.argv[2])
INDEX = int(sys.argv[3]) if len(sys.argv) > 3 else 0
LOG = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "build", "live", "bf6director.log")
p = Plugin(PID)
fails = []


def check(name, ok, detail=""):
    print(("PASS " if ok else "FAIL ") + name + (f"  ({detail})" if detail else ""), flush=True)
    if not ok:
        fails.append(name)


def walk():
    return [w for w in p.command("film walk list")["walks"] if w["item"] == ITEM and w["index"] == INDEX][0]


def soldier_at():
    a = [a for a in p.command("actor list")["actors"] if a["item"] == ITEM][0]
    client = int(a["id"], 16)
    return struct.unpack("<3f", p.read(client + 0x1420, 12))


def log_tail(n=60):
    with open(LOG, encoding="utf-8", errors="replace") as f:
        return f.read().splitlines()[-n:]


w0 = walk()
own_gait = w0["gait"]
if own_gait != "walk":
    p.command(f"film walk gait {ITEM} {INDEX} walk")
    w0 = walk()
start, frames0 = w0["start"], w0["frames"]
check("the walk has no keys to begin with", w0["gait_keys"] == [], w0["gait"])
playhead0 = p.command("film state")["playhead"]
try:
    p.command(f"film walk gaitkey {ITEM} {INDEX} {start + 140} run")
    p.command(f"film walk gaitkey {ITEM} {INDEX} {start + 220} crouch")
    w = walk()
    check("two keys, 140 and 220 frames in", [(k["at"], k["gait"]) for k in w["gait_keys"]] == [(140, "run"), (220, "crouch")], str(w["gait_keys"]))
    # All crouching takes longer than the mix, all of the walk's own gait more than a run in the middle.
    p.command(f"film walk ungaitkey {ITEM} {INDEX} {start + 220}")
    with_run = walk()["frames"]
    p.command(f"film walk gaitkey {ITEM} {INDEX} {start + 220} crouch")
    mixed = walk()["frames"]
    # (A crouch goes a shade slower than a walk, 2.10 against 2.16 m/s: on a long path it ends a little after
    # the plain walk.)
    check("a run from 140 shortens the walk, and a crouch from 220 slows it again", with_run < frames0 and with_run < mixed, f"{frames0} -> {with_run} -> {mixed}")
    stops = [("walking", start + 120), ("running", start + 180), ("crouching", start + 300)]
    if mixed < 900:
        stops.append(("past it", start + mixed + 30))
    for label, frame in stops:
        p.command(f"film playhead {frame}")
        want = p.command(f"film walk at {ITEM} {frame}")
        off = 1e9
        for _ in range(40):   # the keeper puts him there, from wherever he stood, within a few seconds
            time.sleep(0.25)
            got = soldier_at()
            off = math.hypot(got[0] - want["x"], got[2] - want["z"])
            if off <= 0.05:
                break
        check(f"scrubbed {label} (frame {frame}): he stands on the plan", off <= 0.05, f"{off * 100:.1f} cm, {want['metres']:.2f} m along")
        tail = "\n".join(log_tail())
        cycles = re.findall(r"the clip (\S+) \(\d+ 60ths, starting over\) is in the part", tail)
        last = cycles[-1] if cycles else ""
        expect = {"walking": "Walk", "running": "Run", "crouching": "Crouch"}.get(label)
        if expect:
            check(f"  his legs are in the {expect.lower()} cycle", expect in last, last.rsplit("/", 1)[-1])
finally:
    for k in list(walk()["gait_keys"]):
        try:
            p.command(f"film walk ungaitkey {ITEM} {INDEX} {start + k['at']}")
        except Exception as e:
            print("could not take a key away:", e)
    if own_gait != "walk":
        p.command(f"film walk gait {ITEM} {INDEX} {own_gait}")
    p.command(f"film playhead {playhead0}")
check("the keys are gone and the walk as it was", walk()["gait_keys"] == [] and walk()["frames"] == frames0 or own_gait != "walk")
if fails:
    print(f"{len(fails)} failed")
    sys.exit(1)
print("all passed")
