"""Live check of the film's vehicles: hide and show, another version and back, a young vehicle's removal
waiting until the game has set it up, swaps of grown vehicles, and that none of it touches the level's
spawner, boards a crew, binds a follower or wakes the physics guard.

Usage: py -3 tools/live/t_vehicles.py <pid> [item] [x y z]
  item   a vehicle of the film that is made (default: the first one)
  x y z  a clear place for the test vehicle (default: -945 199.1053 122, clear in the Prologue's barracks)

Leaves the film as it found it. Exits 1 when a check fails."""
import sys, time, json
sys.path.insert(0, r"F:\Development\Projects\BF6-Director\tools\live")
from bf6live import Plugin

MATURE = 2.0   # core/vehicle_kinds.h kVehicleMatureSeconds

p = Plugin(int(sys.argv[1]))
fails = []


def check(name, ok, detail=""):
    print(("PASS " if ok else "FAIL ") + name + (f"  ({detail})" if detail else ""), flush=True)
    if not ok:
        fails.append(name)


def held(item):
    for h in p.command("vehicle state")["held"]:
        if h["item"] == item:
            return h


def film(item):
    for v in p.command("film vehicle list")["vehicles"]:
        if v["item"] == item:
            return v


def made(item):
    h = held(item)
    return h if h and int(h["vehicle"], 16) else None


def wait_for(pred, secs, every=0.02):
    t0 = time.perf_counter()
    while time.perf_counter() - t0 < secs:
        r = pred()
        if r:
            return r
        time.sleep(every)
    return None


def spawner_snapshot(s):
    out = []
    for off, n in [(0x190, 24), (0x1B4, 4), (0x1D0, 32), (0x250, 8), (0x130, 16), (0x13C, 8), (0x154, 12)]:
        out.append(p.command(f"r 0x{s + off:X} {n}")["hex"])
    return out


def guard_counts():
    g = p.command("guard state")
    return g["gate_skipped"], g["stepped"], g["refused"]


vehicles = p.command("film vehicle list")["vehicles"]
item = int(sys.argv[2]) if len(sys.argv) > 2 else (vehicles[0]["item"] if vehicles else 0)
spot = sys.argv[3:6] if len(sys.argv) > 5 else ["-945", "199.1053", "122"]
if not made(item):
    print(f"item {item} is not a made vehicle of the film")
    sys.exit(2)
own = film(item)
own_key = held(item)["key"]
kinds = p.command("vehicle kinds")["kinds"]
title = next(k["title"] for k in kinds if k["path"] == own["kit"])
others = [k for k in kinds if k["title"] == title and k["path"] != own["kit"]]
g0 = guard_counts()
vs = p.command("vehicle state")
spawner = int(made(item)["spawner"], 16)
before = spawner_snapshot(spawner)
start_made, start_removed = vs["made"], vs["removed"]
print(f"item {item}: {own['name']}, a {title} ({own['kit'].split('/')[-1]}), key {own_key}; {len(others)} other versions")

# Hidden, then shown.
p.command(f"film vehicle show {item} off")
check("hidden: taken away", wait_for(lambda: not made(item), 4) is not None)
p.command(f"film vehicle show {item} on")
back = wait_for(lambda: (made(item) or {}).get("placed") and made(item), 5)
check("shown: made again and placed", back is not None, back and back["vehicle"])

# Another version, then its own again: the held key itself changes each time (not only the film's kit).
if others:
    other = others[0]
    was = made(item)["vehicle"]
    p.command(f"film vehicle version {item} {other['path']}")
    v = wait_for(lambda: (made(item) or {}).get("key") == other["key"] and made(item)["vehicle"] != was
                 and made(item)["placed"] and made(item), 6)
    check(f"version: {other['version']} made in its place", v is not None, v and (v["key"], v["vehicle"]))
    was = v["vehicle"] if v else was
    p.command(f"film vehicle version {item} {own['kit']}")
    v = wait_for(lambda: (made(item) or {}).get("key") == own_key and made(item)["vehicle"] != was
                 and made(item)["placed"] and made(item), 6)
    check("version: back to its own", v is not None, v and (v["key"], v["vehicle"]))
else:
    print("SKIP version: this model has one version")

# A young vehicle is taken away only once the game has set it up (VehicleMayGo).
r = p.command(f"film vehicle add {own['kit']} {spot[0]} {spot[1]} {spot[2]} 90")
test = r.get("item")
check("add: accepted", bool(r.get("ok")) and bool(test), json.dumps(r)[:200])
if test:
    h = wait_for(lambda: made(test), 5, every=0.005)
    t_made = time.perf_counter()
    check("add: made", h is not None)
    p.command(f"film vehicle remove {test}")
    time.sleep(0.4)
    h = made(test)
    check("young removal: still there 0.4 s after it was asked", h is not None)
    check("young removal: says it waits", bool(h) and "moment" in h.get("note", ""), h and h.get("note"))
    check("young removal: gone from the film at once", film(test) is None)
    gone = wait_for(lambda: held(test) is None, MATURE + 2.0)
    age = time.perf_counter() - t_made
    check("young removal: taken away once grown", gone is not None and age >= MATURE - 0.1,
          f"{age:.2f} s after it was made")

# Swaps of grown vehicles, each made at once after the removal.
if others:
    for i in range(4):
        target = others[0] if i % 2 == 0 else None
        key = target["key"] if target else own_key
        was = made(item)["vehicle"]
        t0 = time.perf_counter()
        p.command(f"film vehicle version {item} {target['path'] if target else own['kit']}")
        v = wait_for(lambda: (made(item) or {}).get("key") == key and made(item)["vehicle"] != was and made(item), 4,
                     every=0.005)
        check(f"swap {i + 1}: a grown vehicle remade at once", v is not None and time.perf_counter() - t0 < 1.0,
              f"{time.perf_counter() - t0:.2f} s")
        time.sleep(MATURE + 0.3)

time.sleep(1.0)
vs = p.command("vehicle state")
after = spawner_snapshot(spawner)
check("the level's spawner as it was", before == after, "" if before == after else f"{before} -> {after}")
check("crews: none in any", all(h["crew"] == 0 for h in vs["held"]), [h["crew"] for h in vs["held"]])
check("followers: none moves a film vehicle", all(f["item"] == 0 for f in p.command("vehicle followers")["followers"]))
check("the film's vehicle is its own again", (made(item) or {}).get("key") == own_key)
for k in range(3):
    time.sleep(1.0)
g1 = guard_counts()
check("physics guard: nothing gated, stepped over or refused", g1 == g0, f"{g0} -> {g1}")
print("made", vs["made"] - start_made, "removed", vs["removed"] - start_removed, "waits", vs["waits"],
      "error", repr(vs["error"]))
print("FAILED:", fails if fails else "none")
sys.exit(1 if fails else 0)
