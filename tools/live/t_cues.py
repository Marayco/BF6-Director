"""Live check of a vehicle's Explode cue (core/vehicle_cue.h, plugin/vehicles.cpp's Destroy and remake).

Usage: py -3 tools/live/t_cues.py <pid> [x y z]
  Puts a throwaway M1 Abrams on open ground (default -900 199.2 100: the Prologue's barracks, 80 m from the
  person's soldier), gives it an Explode cue at frame 120 and checks:
    scrub    past the cue and rested: it is a wreck (the game's Destroy, `film vehicle list` wrecked) and the
             wreck is the same vehicle; scrubbed back before it: a new, whole vehicle stands on the mark
    play     the film played across the cue: wrecked within 1 s of the cue's frame, and whole again after a
             scrub back
    drag     the playhead dragged over the cue and back in 100 ms steps (no rest): nothing is wrecked or made
    twice    an explosion again after a restore
  `frame save cue-whole`, `cue-wreck`, `cue-restored` for the pictures (the game's own frames).
Removes what it adds, puts the playhead back. Exits 1 when a check fails."""
import math
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bf6live import Plugin  # noqa: E402

KIT = "Game/GlacierSP/Gameplay/Hardware/Vehicles/CustomazationAssets/CombatGround/Vehicle_Abrams_Team_SP"
CUE = 120

if len(sys.argv) < 2:
    print(__doc__)
    sys.exit(2)
PID = int(sys.argv[1])
X, Y, Z = (float(v) for v in sys.argv[2:5]) if len(sys.argv) >= 5 else (-900.0, 199.2, 100.0)
p = Plugin(PID)
fails = []


def check(name, ok, detail=""):
    print(("PASS " if ok else "FAIL ") + name + (f"  ({detail})" if detail else ""), flush=True)
    if not ok:
        fails.append(name)


def wait_for(pred, secs, every=0.05):
    t0 = time.perf_counter()
    while time.perf_counter() - t0 < secs:
        r = pred()
        if r:
            return r
        time.sleep(every)
    return None


def listing(item):
    for v in p.command("film vehicle list")["vehicles"]:
        if v["item"] == item:
            return v
    return None


def held(item):
    for h in p.command("vehicle state")["held"]:
        if h["item"] == item:
            return h
    return None


def made_whole(item):
    v = listing(item)
    return v if v and v["made"] and v["placed"] and not v["wrecked"] else None


def wrecked(item):
    v = listing(item)
    return v if v and v["made"] and v["wrecked"] else None


def at_mark(v):
    return math.hypot(v["at"][0] - v["position"][0], v["at"][2] - v["position"][2]) <= 0.05


before = p.command("film state")
playhead0, speed0 = before["playhead"], before["speed"]
item = 0
try:
    item = p.command(f"film vehicle add {KIT} {X} {Y} {Z} 90")["item"]
    whole = wait_for(lambda: made_whole(item), 20)
    check("the tank is made and stands on its mark", bool(whole) and at_mark(whole), str(whole and whole["at"]))
    first = held(item)
    p.command(f"film vehicle cue {item} explode {CUE}")
    p.command("film playhead 40")
    time.sleep(0.6)
    check("before the cue: whole", bool(made_whole(item)))
    p.command("frame save cue-whole")

    # Scrubbed past it and left there.
    p.command(f"film playhead {CUE + 80}")
    w = wait_for(lambda: wrecked(item), 6)
    check("past the cue, rested: a wreck", bool(w), str(w and w["note"]))
    h = held(item)
    check("the wreck is the vehicle it was (the game's Destroy, not a new one)", bool(h) and bool(first) and h["handle"] == first["handle"])
    puts_at_wreck = h["puts"] if h else -1
    time.sleep(1.5)
    p.command("frame save cue-wreck")
    check("and it is not held while it burns (no more puts)", bool(held(item)) and held(item)["puts"] == puts_at_wreck)

    # Scrubbed back before the cue.
    p.command("film playhead 40")
    back = wait_for(lambda: made_whole(item), 12)
    check("back before the cue: a new, whole vehicle on the mark", bool(back) and at_mark(back), str(back and back["at"]))
    h2 = held(item)
    check("it is a new vehicle", bool(h2) and h2["handle"] != first["handle"])
    p.command("frame save cue-restored")

    # Played across.
    p.command("film playhead 60")
    time.sleep(0.5)
    p.command("film play")
    t_play = time.perf_counter()
    w = wait_for(lambda: wrecked(item), 6)
    waited = time.perf_counter() - t_play
    p.command("film stop")
    # 60 -> 120 is 1 s of film at 1x; the Destroy comes within a keeper pass of it.
    check("played across the cue: wrecked at its frame (within about a second after it)", bool(w) and 0.8 <= waited <= 2.2, f"{waited:.2f} s")
    p.command("film playhead 40")
    check("scrubbed back after: whole again", bool(wait_for(lambda: made_whole(item), 12)))

    # Dragged over the cue and back without a rest: nothing happens.
    made0 = p.command("vehicle state")["made"]
    for f in (100, 140, 100, 140, 100):
        p.command(f"film playhead {f}")
        time.sleep(0.1)
    time.sleep(0.2)
    now = p.command("vehicle state")["made"]
    check("dragged over the cue without resting: not wrecked, nothing made again", bool(made_whole(item)) and now == made0, f"made {made0} -> {now}")

    # Again after a restore.
    p.command(f"film playhead {CUE + 80}")
    check("the same cue wrecks it again", bool(wait_for(lambda: wrecked(item), 6)))
finally:
    if item:
        try:
            p.command("film playhead 0")
            p.command(f"film vehicle uncue {item} {CUE}")
        except Exception:
            pass
        try:
            wait_for(lambda: False, 2.5)   # the game's own wreck must be 2 s old before it may go
            p.command(f"film vehicle remove {item}")
        except Exception as e:
            print("could not remove the tank:", e)
    try:
        p.command(f"film playhead {playhead0}")
        p.command(f"film speed {speed0}")
    except Exception:
        pass
if fails:
    print(f"{len(fails)} failed")
    sys.exit(1)
print("all passed")
