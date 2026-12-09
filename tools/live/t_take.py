"""Live check of an actor's take (k8, 2026-12-08): a made-up recording of the person (still, 3 m straight on
while turning 0.6 rad, still) is put on an actor's track with `film walk take`; then the film is scrubbed
and played, and the soldier is held to the plan (`film walk at`).
t_take.py <pid> <item> [start frame]"""
import json, math, os, struct, sys, tempfile, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bf6live import Plugin  # noqa: E402

PID = int(sys.argv[1])
ITEM = int(sys.argv[2])
START = int(sys.argv[3]) if len(sys.argv) > 3 else 60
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


def soldier():
    for a in cmd("actor list").get("actors", []):
        if a.get("item") == ITEM:
            return a
    return None


def wrapped(a):
    return (a + math.pi) % (2 * math.pi) - math.pi


before = soldier()
if before is None:
    print(f"no soldier for actor {ITEM}")
    sys.exit(1)
client = int(before["id"], 16)

# The person, sampled 30 times a second, setting off where the actor stands and the way he faces (a first
# take puts his mark where the recording began). He looks along (-sin h, 0, -cos h).
h0 = before["heading"]
samples = []
for i in range(0, 106):
    t = i / 30.0
    walked = min(max(t - 0.5, 0.0), 2.0) / 2.0 * 3.0
    turn = min(max(t - 1.5, 0.0), 1.0) * 0.6
    samples.append([t, before["x"] - math.sin(h0) * walked, before["y"], before["z"] - math.cos(h0) * walked, h0 + turn])
path = os.path.join(tempfile.gettempdir(), "bf6d-take.json")
with open(path, "w") as f:
    json.dump(samples, f)
reply = cmd(f"film walk take {ITEM} {START} {path}")
check("the take is put on his track", reply.get("ok") is True, json.dumps(reply)[:200])
takes = [w for w in reply.get("walks", []) if w.get("item") == ITEM and w.get("take")]
check("as one walk named for its take", len(takes) == 1, json.dumps(takes)[:200])
if not takes:
    sys.exit(1)
take = takes[0]
print(f"take: {json.dumps(take)}", flush=True)
check("its keys are thinned (fewer than the 106 samples, at least the ends)", 2 <= take.get("take_keys", 0) < 106,
      f"{take.get('take_keys')}")
check("it lasts as long as it was recorded (3.5 s)", abs(take.get("seconds", 0) - 3.5) < 0.05, f"{take.get('seconds')}")
check("it covers the ground walked (3 m)", abs(take.get("metres", 0) - 3.0) < 0.05, f"{take.get('metres')}")

state = cmd("film state")
fps = state.get("fps", 60) or 60
frames = take["frames"]

# Scrubbing: at each frame he stands where the plan says, facing its way.
cmd("film stop")
offs, turns = [], []
for f in [START, START + 30, START + 60, START + 90, START + 120, START + 150, START + frames - 1, START + frames + 30]:
    cmd(f"film playhead {f}")
    time.sleep(1.5)
    a = soldier()
    w = cmd(f"film walk at {ITEM} {f}")
    if a is None or not w.get("ok"):
        print(f"  frame {f}: no reading", flush=True)
        continue
    off = math.hypot(a["x"] - w["x"], a["z"] - w["z"])
    turn = abs(wrapped(a["heading"] - w["heading"]))
    offs.append(off)
    turns.append(turn)
    print(f"  frame {f}: plan ({w['x']:.3f}, {w['z']:.3f}) h {w['heading']:.3f}; he ({a['x']:.3f}, {a['z']:.3f}) "
          f"h {a['heading']:.3f}: off {off:.3f} m, {math.degrees(turn):.1f} deg", flush=True)
check("scrubbed, he stands on the plan (< 0.1 m)", bool(offs) and max(offs) < 0.1, f"max {max(offs or [0]):.3f}")
check("and faces its way (< 5 deg)", bool(turns) and max(turns) < math.radians(5),
      f"max {math.degrees(max(turns or [0])):.1f}")
first = cmd(f"film walk at {ITEM} {START}")
last = cmd(f"film walk at {ITEM} {START + frames}")
moved = math.hypot(last.get("x", 0) - first.get("x", 0), last.get("z", 0) - first.get("z", 0))
check("the plan carries him 3 m", abs(moved - 3.0) < 0.05, f"{moved:.3f}")
check("and turns him 0.6 rad", abs(abs(wrapped(last.get("heading", 0) - first.get("heading", 0))) - 0.6) < 0.02,
      f"{wrapped(last.get('heading', 0) - first.get('heading', 0)):.3f}")

# Playing at 1x: he keeps to the plan as it runs.
cmd(f"film playhead {max(0, START - 10)}")
time.sleep(1.5)
k0 = cmd("stage state")
cmd("film play")
t0 = time.time()
live = []
while time.time() - t0 < (frames + 40) / fps + 3:
    # His client soldier's own position (+0x1420), read at once: `actor list` is the director's reading of
    # every 250 ms, too old for a soldier walking 1.5 m a second.
    f0 = cmd("film state").get("time", 0)
    x, y, z = struct.unpack("<3f", p.read(client + 0x1420, 12))
    a = {"x": x, "y": y, "z": z}
    f1 = cmd("film state").get("time", 0)
    if START + 3 < f0 < START + frames - 3:
        w = cmd(f"film walk at {ITEM} {(f0 + f1) / 2:.2f}")
        live.append(math.hypot(a["x"] - w.get("x", 0), a["z"] - w.get("z", 0)))
        if "-v" in sys.argv:
            print(f"  t {(f0 + f1) / 2:7.2f} (read over {f1 - f0:4.1f}): off {live[-1]:.3f} m, plan metres "
                  f"{w.get('metres', 0):.3f}", flush=True)
    if f0 > START + frames + 20:
        break
    time.sleep(0.08)
cmd("film stop")
k1 = cmd("stage state")
diffs = {key: k1.get(key, 0) - k0.get(key, 0) for key in ("moves", "glides", "turns", "releases", "failures")}
print(f"play: {len(live)} samples, off mean {sum(live) / max(1, len(live)):.3f} m, max {max(live or [0]):.3f} m; "
      f"stage {json.dumps(diffs)}", flush=True)
check("played, he keeps to the plan (max < 0.35 m)", bool(live) and max(live) < 0.35, f"max {max(live or [0]):.3f}")
check("glided, not teleported", diffs["glides"] > 0 and diffs["failures"] == 0, json.dumps(diffs))
print("FAILS:", fails, flush=True)
