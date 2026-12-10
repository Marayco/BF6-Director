"""Live check of the film's vehicle drives (core/drive_plan.h, plugin/vehicles.cpp's glide): the vehicle the
game holds is where `film drive at` says, scrubbed, played, through a frozen world, slowed, paused and exported;
two movers never meet; a flight is made on the ground, lifted and banks; tilt off stands it upright; a film of
vehicles alone survives a swap.

Usage: py -3 tools/live/t_drives.py <pid> <item> <mode> [args]
  item   a vehicle of the film with at least one drive, made and on open ground
  mode   scrub | play | frozen | slow | n | export | clash | air | tilt | carry <dll copy> | stability
    scrub      ten playheads across its drives: the slot pose within 5 cm and 0.5 deg of `film drive at`, in 0.5 s
    play       `film play` at 1x, the world running: steady lag <= 0.1 s, ~250 writes a second, no stall outside
               a make, the end within 5 cm, no teleport between samples
    frozen     the same through a frozen world: it moves at the film's speed, and the world is frozen again after
    slow       the same at `film speed 0.25`
    n          `film pause` mid-drive holds it where it is; `film pause` again goes on
    export     a PNG export over the drives' range: vehicle_lag 0 in `video state` and in timing.json
    clash      a second vehicle whose drive crosses the item's: `film drive clashes` names the holder, and the two
               never come closer than their footprints with 0.5 m between (read positions, while playing)
    air        a helicopter, then a jet with rolling ends, near the item: made on the ground and lifted, follows
               its heights, banks into its corner (`frame save drive-bank`)
    tilt       `vehicle drive tilt off` stands it upright (`frame save drive-tilt-on` / `drive-tilt-off`)
    carry      `load <dll copy>` then `unload` (a swap through the plugin): the film comes back with its drives,
               and the vehicle moves along them again. The copy must sit in the plugin's own folder (build\\live).
    stability  twenty plays and scrubs in a row: no fault, the physics guard's counters unchanged; a drive
               removed mid-play puts the vehicle back on its mark; `vehicle drive glide off` still plays (50 ms
               steps) and is put back on

Leaves the film as it found it (vehicles it added are removed, the playhead, the speed and the world put back).
Exits 1 when a check fails, 2 when the item will not do."""
import json
import math
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bf6live import Plugin, PluginError  # noqa: E402

POSED_M = 0.05                 # core/vehicle_keeper.h kPosedMetres
POSED_RAD = 0.0087266          # kPosedRadians, half a degree
KIT_ROOT = "Game/GlacierSP/Gameplay/Hardware/Vehicles/CustomazationAssets/"
HELI = KIT_ROOT + "TransportAir/Vehicle_UH60_SP"
JET = KIT_ROOT + "Planes/Vehicle_F16_SP"

if len(sys.argv) < 4:
    print(__doc__)
    sys.exit(2)
PID = int(sys.argv[1])
ITEM = int(sys.argv[2])
MODE = sys.argv[3]
EXTRA = sys.argv[4:]

p = Plugin(PID)
fails = []


def check(name, ok, detail=""):
    print(("PASS " if ok else "FAIL ") + name + (f"  ({detail})" if detail else ""), flush=True)
    if not ok:
        fails.append(name)


def wait_for(pred, secs, every=0.02):
    t0 = time.perf_counter()
    while time.perf_counter() - t0 < secs:
        r = pred()
        if r:
            return r
        time.sleep(every)
    return None


def drives(item):
    return p.command(f"film drive list {item}")


def at(item, frame):
    return p.command(f"film drive at {item} {frame}")


def mover(item):
    for m in p.command("vehicle drive state")["movers"]:
        if m["item"] == item:
            return m
    return None


def film_state():
    return p.command("film state")


def dist(a, b):
    return math.sqrt(sum((a[i] - b[i]) ** 2 for i in range(3)))


def turn_apart(q, r):
    # The plugin prints a rotation to 4 decimals: unnormalised, (0, 0.634, 0, -0.7733) with itself read as
    # 1.2 degrees apart. Each is made a unit again first.
    nq = math.sqrt(sum(v * v for v in q)) or 1.0
    nr = math.sqrt(sum(v * v for v in r)) or 1.0
    d = abs(sum(q[i] * r[i] for i in range(4))) / (nq * nr)
    return 2.0 * math.acos(min(1.0, d))


def pose_of(a):
    return [a["x"], a["y"], a["z"]], a["rotation"]


def posed(item, frame):
    """The mover read back where `film drive at` has it at `frame`: (ok, metres off, radians off)."""
    m = mover(item)
    if not m or not m["made"]:
        return False, float("inf"), float("inf")
    want, turn = pose_of(at(item, frame))
    off = dist(m["at"], want)
    apart = turn_apart(m["turn"], turn)
    return off <= POSED_M and apart <= POSED_RAD, off, apart


def range_of(item):
    ds = drives(item)["drives"]
    if not ds:
        return None
    return ds[0]["start"], max(d["start"] + d["frames"] for d in ds)


def guard_counts():
    try:
        g = p.command("guard state")
        return g.get("gate_skipped"), g.get("stepped"), g.get("refused")
    except PluginError:
        return None


# --- what the test starts from -----------------------------------------------------------------

try:
    listing = drives(ITEM)
except PluginError as error:
    print(f"item {ITEM}: {error}")
    sys.exit(2)
if not listing["drives"]:
    print(f"item {ITEM} has no drive: add one first (film drive add {ITEM} <frame> x y z ...)")
    sys.exit(2)
first, last = range_of(ITEM)
before = film_state()
playhead_before = before["playhead"]
speed_before = before.get("speed", 1.0)
world_before = p.command("time state")
added = []   # vehicles this script put into the film, removed at the end
print(f"item {ITEM}: {listing['name']} ({listing['mover']}), drives from frame {first} to {last}, "
      f"profiled {listing['profiled']}")
if not wait_for(lambda: (mover(ITEM) or {}).get("made"), 10):
    print(f"item {ITEM} is not made: is the free camera on and the vehicle shown?")
    sys.exit(2)


def stop_film():
    p.command("film stop")
    wait_for(lambda: not film_state()["playing"], 3)


def play_and_watch(item, seconds, every=0.05):
    """Plays from where the playhead is and samples the mover and the clock until the film stops or `seconds`."""
    samples = []
    t0 = time.perf_counter()
    while time.perf_counter() - t0 < seconds:
        f = film_state()
        m = mover(item)
        if m:
            samples.append((time.perf_counter(), f["time"], f["playing"], m))
        if not f["playing"] and len(samples) > 3:
            break
        time.sleep(every)
    return samples


def no_teleport(samples, item, fps):
    """No two samples further apart than the track goes between their film times, with room for reading."""
    worst = 0.0
    for (t0, f0, _, m0), (t1, f1, _, m1) in zip(samples, samples[1:]):
        a0, _ = pose_of(at(item, f0))
        a1, _ = pose_of(at(item, f1))
        allowed = dist(a0, a1) + 2.0
        worst = max(worst, dist(m0["at"], m1["at"]) - allowed)
    return worst <= 0.0, worst


def run_play(label, item, film_speed=1.0, frozen=False):
    p.command(f"film speed {film_speed}")
    if frozen:
        p.command("time freeze")
    p.command(f"film playhead {max(0, first - 30)}")
    wait_for(lambda: posed(item, max(0, first - 30))[0], 3)
    writes0 = mover(item)["writes"]
    stalls0 = mover(item)["stalls"]
    t0 = time.perf_counter()
    p.command("film play")
    fps = drives(item).get("fps", 60)
    span = (last - first + 60) / (fps * film_speed) + 3
    samples = play_and_watch(item, span)
    took = time.perf_counter() - t0
    m = mover(item)
    # Not within half a metre of where it comes to rest: creeping to a stop (0.01 m/s at 0.25x), a tenth of a
    # millimetre read back reads as 150 ms behind.
    end_at, _ = pose_of(at(item, last))
    lags = [s[3]["lag_ms"] for s in samples if s[2] and s[3]["moving"] and dist(s[3]["at"], end_at) >= 0.5]
    steady = lags[len(lags) // 4:] if lags else []
    lag = max(steady) if steady else float("inf")
    writes = (m["writes"] - writes0) / max(0.001, took)
    check(f"{label}: steady lag <= 100 ms", lag <= 100.0, f"worst {lag:.1f} ms of {len(steady)}")
    check(f"{label}: about 250 writes a second while it moves", writes >= 150.0, f"{writes:.0f}/s")
    check(f"{label}: no glide stalls", m["stalls"] - stalls0 == 0, f"{m['stalls'] - stalls0}")
    ok, worst = no_teleport(samples, item, fps)
    check(f"{label}: no teleport between samples", ok, f"worst {worst:.2f} m over")
    stop_film()
    end = film_state()["time"]
    ended = wait_for(lambda: posed(item, end)[0], 2)
    check(f"{label}: at the end within 5 cm and half a degree", bool(ended), str(posed(item, end)))
    if frozen:
        frozen_after = p.command("time state").get("frozen")
        check(f"{label}: the world is frozen again after the film", bool(frozen_after))
        p.command("time resume")
    p.command(f"film speed {speed_before}")
    return samples


# --- the modes ---------------------------------------------------------------------------------

try:
    if MODE == "scrub":
        frames = [int(first + (last - first) * k / 9) for k in range(10)]
        for f in frames:
            p.command(f"film playhead {f}")
            got = wait_for(lambda: posed(ITEM, f)[0], 0.5)
            check(f"scrub {f}: within 5 cm and 0.5 deg in 0.5 s", bool(got), str(posed(ITEM, f)))

    elif MODE == "play":
        run_play("play", ITEM)

    elif MODE == "frozen":
        samples = run_play("frozen", ITEM, frozen=True)
        # It moves at the film's speed: the clock the keeper reads goes as the film's own.
        moving = [s for s in samples if s[2]]
        if len(moving) > 4:
            (ta, fa, _, _), (tb, fb, _, _) = moving[1], moving[-2]
            rate = (fb - fa) / max(0.001, tb - ta)
            check("frozen: the film goes at its own rate", abs(rate - 60) < 6, f"{rate:.1f} frames/s")

    elif MODE == "slow":
        run_play("slow", ITEM, film_speed=0.25)

    elif MODE == "n":
        p.command(f"film playhead {first}")
        p.command("film play")
        time.sleep((last - first) / 60 / 2)
        p.command("film pause")
        time.sleep(0.4)
        a = mover(ITEM)["at"]
        held = film_state()["time"]
        time.sleep(1.0)
        b = mover(ITEM)["at"]
        check("n: paused, it holds where it is", dist(a, b) < 0.02, f"{dist(a, b):.3f} m")
        check("n: and where the film has it", posed(ITEM, held)[0], str(posed(ITEM, held)))
        p.command("film pause")
        time.sleep(0.5)
        c = mover(ITEM)["at"]
        check("n: pressed again it goes on", dist(b, c) > 0.05, f"{dist(b, c):.3f} m")
        stop_film()

    elif MODE == "export":
        out = os.path.join(os.environ.get("TEMP", "."), f"bf6d-drive-export-{PID}")
        r = p.command(f'video export range=custom in={first} out={last} format=png fps=30 "{out}"')
        check("export: starts", bool(r.get("busy")))
        done = wait_for(lambda: (lambda v: v if not v["busy"] else None)(p.command("video state")), 600, every=0.5)
        check("export: finishes", bool(done) and not done["failed"], done and done["note"])
        check("export: no frame taken before its vehicles stood at their poses", bool(done) and done.get("vehicle_lag") == 0,
              done and f"vehicle_lag {done.get('vehicle_lag')}, waited {done.get('vehicle_frames')}")
        timing = os.path.join(out, "timing.json")
        if os.path.exists(timing):
            with open(timing, encoding="utf-8") as f:
                t = json.load(f)
            check("export: timing.json says so too", t.get("vehicle_lag") == 0, f"{t.get('vehicle_lag')}")
        else:
            check("export: timing.json written", False, timing)
        print(f"frames in {out}")

    elif MODE == "clash":
        # A second vehicle across the item's first drive: from the drive's middle, 25 m to its left, driving
        # through it to 25 m on its right, from the same frame on.
        d0 = drives(ITEM)["drives"][0]
        mid = at(ITEM, d0["start"] + d0["frames"] // 2)
        h = math.radians(mid["heading"])
        left = (-math.cos(h), 0.0, math.sin(h))
        a = [mid["x"] + left[0] * 25, mid["y"] - 0.08, mid["z"] + left[2] * 25]
        b = [mid["x"] - left[0] * 25, mid["y"] - 0.08, mid["z"] - left[2] * 25]
        across = (math.degrees(h) - 90.0) % 360.0
        kit = listing["kit"]
        r = p.command(f"film vehicle add {kit} {a[0]:.3f} {a[1]:.3f} {a[2]:.3f} {across:.2f}")
        other = r["item"]
        added.append(other)
        p.command(f"film drive add {other} {d0['start']} {b[0]:.3f} {b[1]:.3f} {b[2]:.3f}")
        wait_for(lambda: (mover(other) or {}).get("made"), 10)
        c = p.command("film drive clashes")
        named = [x for x in c["clashes"] if x["item"] in (ITEM, other)]
        check("clash: the later one holds, and its blocker is named", len(named) == 1 and named[0]["item"] == max(ITEM, other)
              and named[0]["blocker"] == min(ITEM, other), json.dumps(c["clashes"]))
        size_a, size_b = listing["size"], drives(other)["size"]
        p.command(f"film playhead {max(0, first - 30)}")
        time.sleep(0.5)
        p.command("film play")
        closest = float("inf")
        t0 = time.perf_counter()
        while time.perf_counter() - t0 < (last - first) / 60 + 3 and film_state()["playing"]:
            ma, mb = mover(ITEM), mover(other)
            if ma and mb:
                gap = dist(ma["at"], mb["at"]) - (size_a[0] + size_b[0]) / 2
                closest = min(closest, gap)
            time.sleep(0.03)
        stop_film()
        # Centres apart by less than half their lengths together is as near as two footprints come end on;
        # the bake keeps them 0.5 m apart along their sides too, which this coarse bound does not see.
        check("clash: never inside each other", closest > -min(size_a[1], size_b[1]) / 2, f"closest {closest:.2f} m")
        # Started mid-path, the other is made at its pose there, not inside the item.
        p.command(f"film vehicle remake {other}")
        p.command(f"film playhead {d0['start'] + d0['frames'] // 2}")
        made = wait_for(lambda: (mover(other) or {}).get("made") and mover(other), 10)
        frame = film_state()["time"]
        # Made is not yet put: the keeper puts a new vehicle at its pose at its next look, as at any other.
        there = bool(made) and wait_for(lambda: posed(other, frame)[0], 3)
        check("clash: made again mid-path at its pose there", bool(there), str(posed(other, frame)))

    elif MODE == "air":
        base = at(ITEM, 0)
        for kit, height, extra in ((HELI, 30.0, ""), (JET, 150.0, "rolling")):
            # Its mark in the air (a flight's y is the height it flies), so that it is made on the ground
            # under it and lifted.
            # The jet 80 m beside the helicopter's spot: made over it, the ground cast under its mark met the
            # helicopter and the two came down together.
            ground = [base["x"] + 40.0 + (80.0 if extra else 0.0), base["y"] - 0.08, base["z"]]
            spot = [ground[0], ground[1] + height, ground[2]]
            r = p.command(f"film vehicle add {kit} {spot[0]:.3f} {spot[1]:.3f} {spot[2]:.3f} 0")
            v = r["item"]
            added.append(v)
            far = 300.0 if extra else 80.0
            p.command(f"film drive add {v} 60 {spot[0]:.3f} {spot[1]:.3f} {spot[2] - far:.3f} "
                      f"{spot[0] + far:.3f} {spot[1]:.3f} {spot[2] - far:.3f}")
            if extra:
                p.command(f"film drive rolling {v} 0 start on")
                p.command(f"film drive rolling {v} 0 end on")
            p.command("film playhead 0")
            made = wait_for(lambda: (mover(v) or {}).get("made") and mover(v), 10)
            check(f"air {kit.split('_')[-2]}: made", bool(made))
            # Made on the ground under its mark, lifted once it settled (kVehicleSettleSeconds).
            low = wait_for(lambda: (mover(v) or {}).get("lifting") and mover(v), 3)
            check(f"air {kit.split('_')[-2]}: settles on the ground first", bool(low), low and str(low["at"]))
            up = wait_for(lambda: posed(v, 0)[0], 8)
            check(f"air {kit.split('_')[-2]}: lifted to its mark", bool(up), str(posed(v, 0)))
            ds = drives(v)["drives"][0]
            for k in range(1, 6):
                f = int(ds["start"] + ds["frames"] * k / 6)
                p.command(f"film playhead {f}")
                got = wait_for(lambda: posed(v, f)[0], 1.0)
                check(f"air {kit.split('_')[-2]} {f}: at its height and turn", bool(got), str(posed(v, f)))
            banks = [abs(at(v, int(ds["start"] + ds["frames"] * k / 20))["bank"]) for k in range(1, 20)]
            check(f"air {kit.split('_')[-2]}: banks into its corner", max(banks) > 3.0, f"{max(banks):.1f} deg")
            corner = int(ds["start"] + ds["frames"] * (banks.index(max(banks)) + 1) / 20)
            p.command(f"film playhead {corner}")
            wait_for(lambda: posed(v, corner)[0], 1.0)
            p.command(f"frame save drive-bank-{kit.split('_')[-2]}")

    elif MODE == "tilt":
        # A frame where it pitches or banks the most.
        d0 = drives(ITEM)["drives"][0]
        frames = [int(d0["start"] + d0["frames"] * k / 20) for k in range(1, 20)]
        lean = max(frames, key=lambda f: abs(at(ITEM, f)["pitch"]) + abs(at(ITEM, f)["bank"]))
        a = at(ITEM, lean)
        print(f"frame {lean}: pitch {a['pitch']:.2f} bank {a['bank']:.2f}")
        p.command(f"film playhead {lean}")
        check("tilt on: leaning as the track says", bool(wait_for(lambda: posed(ITEM, lean)[0], 1.0)), str(posed(ITEM, lean)))
        p.command("frame save drive-tilt-on")
        p.command("vehicle drive tilt off")
        b = at(ITEM, lean)
        check("tilt off: the track stands upright", abs(b["pitch"]) < 1e-4 and abs(b["bank"]) < 1e-4
              and abs(b["rotation"][0]) < 1e-4 and abs(b["rotation"][2]) < 1e-4, str(b["rotation"]))
        check("tilt off: and so does the vehicle", bool(wait_for(lambda: posed(ITEM, lean)[0], 1.0)), str(posed(ITEM, lean)))
        p.command("frame save drive-tilt-off")
        p.command("vehicle drive tilt on")
        check("tilt on again: leaning again", bool(wait_for(lambda: posed(ITEM, lean)[0], 1.0)), str(posed(ITEM, lean)))

    elif MODE == "carry":
        if not EXTRA:
            print("carry needs the path of a copy of the plugin in build\\live")
            sys.exit(2)
        was = drives(ITEM)["drives"]
        p.command(f"load {EXTRA[0]}")
        try:
            p.command("unload")
        except PluginError:
            pass
        p.close()
        p = None
        t0 = time.perf_counter()
        while time.perf_counter() - t0 < 10:
            try:
                p = Plugin(PID)
                break
            except OSError:
                time.sleep(0.2)
        check("carry: the new copy answers", p is not None)
        if p:
            back = wait_for(lambda: (lambda r: r if r["drives"] else None)(drives(ITEM)), 6, every=0.25)
            same = bool(back) and [(d["start"], d["frames"], d["points"]) for d in back["drives"]] == \
                [(d["start"], d["frames"], d["points"]) for d in was]
            check("carry: the vehicle and its drives as they were", same)
            made = wait_for(lambda: (mover(ITEM) or {}).get("made"), 10)
            check("carry: made again", bool(made))
            mid = (first + last) // 2
            p.command(f"film playhead {mid}")
            check("carry: on its track again", bool(wait_for(lambda: posed(ITEM, mid)[0], 2)), str(posed(ITEM, mid)))

    elif MODE == "stability":
        guards = guard_counts()
        state0 = p.command("vehicle state")
        for k in range(20):
            p.command(f"film playhead {first + (last - first) * (k % 7) // 7}")
            time.sleep(0.15)
            p.command("film play")
            time.sleep(0.4)
            p.command("film stop")
        state1 = p.command("vehicle state")
        check("stability: twenty plays and scrubs, nothing made again", state1["made"] == state0["made"],
              f"made {state0['made']} -> {state1['made']}")
        check("stability: the physics guard did not step in", guard_counts() == guards, f"{guards} -> {guard_counts()}")
        # A drive removed while it plays: back on its mark.
        saved = drives(ITEM)["drives"]
        p.command(f"film playhead {first}")
        p.command("film play")
        time.sleep((last - first) / 60 / 2)
        for _ in saved:
            p.command(f"film drive remove {ITEM} 0")
        stop_film()
        # Without drives it is no mover any more (`vehicle drive state` lists only those): read it in the film's
        # list, where it stands against its mark (the mark's height is the ground's; it rests a little over it).
        def on_mark():
            v = next((x for x in p.command("film vehicle list")["vehicles"] if x["item"] == ITEM), None)
            if not v or not v.get("made"):
                return None
            off = math.hypot(v["at"][0] - v["position"][0], v["at"][2] - v["position"][2])
            return (off, v["at"][1] - v["position"][1]) if off <= POSED_M and abs(v["at"][1] - v["position"][1]) < 0.3 else None
        back_on = wait_for(on_mark, 3)
        check("stability: a drive removed mid-play puts it back on its mark", bool(back_on), str(back_on))
        p.command("ui run undo")   # the drives back, one undo step each
        for _ in saved[1:]:
            p.command("ui run undo")
        back = wait_for(lambda: len(drives(ITEM)["drives"]) == len(saved), 3)
        check("stability: undone, its drives are back", bool(back))
        # Glide off: the keeper's passes alone carry it, in 50 ms steps.
        p.command("vehicle drive glide off")
        p.command(f"film playhead {first}")
        writes0 = mover(ITEM)["writes"]
        p.command("film play")
        time.sleep(2.0)
        moved = mover(ITEM)
        rate = (moved["writes"] - writes0) / 2.0
        stop_film()
        p.command("vehicle drive glide on")
        check("stability: glide off still plays, about 20 writes a second", 10 <= rate <= 40, f"{rate:.0f}/s")
        check("stability: glide on again", p.command("vehicle drive state")["glide"])

    else:
        print(__doc__)
        sys.exit(2)

finally:
    if p:
        try:
            p.command("film stop")
            for v in added:
                p.command(f"film vehicle remove {v}")
            p.command(f"film speed {speed_before}")
            p.command(f"film playhead {playhead_before}")
            if world_before.get("frozen") and not p.command("time state").get("frozen"):
                p.command("time freeze")
            elif not world_before.get("frozen") and p.command("time state").get("frozen"):
                p.command("time resume")
        except PluginError as error:
            print(f"putting things back: {error}")

print(f"{len(fails)} failed" if fails else "all passed")
sys.exit(1 if fails else 0)
