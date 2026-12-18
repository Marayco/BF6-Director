"""Walk check after the always-glide fix (rm29). Plays the film over each actor's first walk at the
speeds given, sampling the soldier against the plan, and reads the stage's counters and the log.
t_walkcheck.py <pid> [speed ...]   (default 1 0.25)"""
import json, math, os, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bf6live import Plugin  # noqa: E402

PID = int(sys.argv[1])
SPEEDS = [float(v) for v in sys.argv[2:]] or [1.0, 0.25]
LOG = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "build", "live", "bf6director.log")
p = Plugin(PID)
fails = []


def check(name, ok, detail=""):
    print(("PASS " if ok else "FAIL ") + name + (f"  [{detail}]" if detail else ""), flush=True)
    if not ok:
        fails.append(name)


def cmd(text):
    try:
        return p.command(text)
    except Exception as e:  # noqa: BLE001
        print("  !", text, "->", e, flush=True)
        return {}


def soldier_of(item):
    for a in cmd("actor list").get("actors", []):
        if a.get("item") == item:
            return a
    return None


state = cmd("film state")
before_playhead = state.get("playhead", 0)
before_speed = state.get("speed", 1.0)
fps = state.get("fps", 30) or 30
walks = cmd("film walk list").get("walks", [])
if not walks:
    print("no walks in the film")
    sys.exit(1)
walk = walks[0]
item, start, frames = walk["item"], walk["start"], walk["frames"]
print(f"actor {item}: walk {walk['gait']} from {start}, {frames} frames, {walk['metres']:.2f} m, {walk['seconds']:.2f} s")

for speed in SPEEDS:
    cmd(f"film speed {speed}")
    cmd("film stop")
    cmd(f"film playhead {max(0, start - 10)}")
    time.sleep(1.5)
    k0 = cmd("stage state")
    mark = os.path.getsize(LOG)
    cmd("film play")
    t0 = time.time()
    offs, back = [], 0
    last_d = None
    saved = 0
    budget = (frames + 40) / fps / speed + 3.0
    while time.time() - t0 < budget:
        f0 = cmd("film state").get("time", 0)
        a = soldier_of(item)
        f1 = cmd("film state").get("time", 0)
        if a is None:
            time.sleep(0.1)
            continue
        w = cmd(f"film walk at {item} {(f0 + f1) / 2:.2f}")
        off = math.hypot(a["x"] - w.get("x", 0), a["z"] - w.get("z", 0))
        if start + 3 < f0 < start + frames - 3:
            offs.append(off)
            # Along the walk the covered ground only grows: a step back is a jump back.
            d = w.get("metres", 0)
            if last_d is not None and d < last_d - 0.05:
                back += 1
            last_d = d
            if saved < 2 and f0 > start + frames * (0.35 + 0.3 * saved):
                cmd(f"frame save walk-{str(speed).replace('.', '_')}-{saved}")
                saved += 1
        if f0 > start + frames + 25:
            break
        time.sleep(0.08)
    cmd("film stop")
    time.sleep(3.0)   # the host's own clip comes back after the linger
    k1 = cmd("stage state")
    with open(LOG, "rb") as f:
        f.seek(mark)
        lines = f.read().decode("utf-8", "replace").splitlines()
    teleports = [l for l in lines if "cannot glide" in l]
    for l in lines:
        if any(s in l for s in ("cannot glide", "is in the part", "own clip again", "walk", "stride")):
            print("  log:", l[11:200], flush=True)
    diffs = {key: k1.get(key, 0) - k0.get(key, 0) for key in ("moves", "glides", "turns", "releases", "failures")}
    print(f"speed {speed}: {len(offs)} samples, off mean {sum(offs) / max(1, len(offs)):.3f} m, "
          f"max {max(offs or [0]):.3f} m; stage {json.dumps(diffs)}", flush=True)
    check(f"{speed}x: the soldier keeps to the plan (max < 0.35 m)", bool(offs) and max(offs) < 0.35,
          f"max {max(offs or [0]):.3f}")
    check(f"{speed}x: no teleport for want of a glide", not teleports, f"{len(teleports)}")
    check(f"{speed}x: glided", diffs["glides"] > 0, f"{diffs['glides']}")

cmd(f"film speed {before_speed}")
cmd(f"film playhead {before_playhead}")
print("FAILS:", fails, flush=True)
