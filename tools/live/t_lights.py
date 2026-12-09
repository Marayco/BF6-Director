"""Live check of lights on the film's timeline (2026-12-09): lamps of the level and one raw light keyed
off and on, scrubbed, played, scrubbed in a frozen world; many lamps at once; the level switching a held
light back (a fight); the film letting go (use off, remove) and undo; every light given back as the level
had it.

t_lights.py <pid> [phases: k p f r m g]
  k: keys and scrubbing      p: playing through the keys (soft switches, on time)
  f: a frozen world          r: a raw light (sphere or spot)
  m: many lamps at once      g: a fight, use off/on, remove, undo

The film's own items are left as they were; the lights the test adds are removed at its end, and the
playhead goes back. The camera is not moved."""
import math, os, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bf6live import Plugin  # noqa: E402

PID = int(sys.argv[1])
PHASES = sys.argv[2:] or ["k", "p", "f", "r", "m", "g"]
p = Plugin(PID)
fails = []
added = []


def check(name, ok, detail=""):
    print(("PASS " if ok else "FAIL ") + name + (f"  [{detail}]" if detail else ""))
    if not ok:
        fails.append(name)


def cmd(text):
    return p.command(text)


def try_cmd(text):
    """The reply, or the error's text: for what should be refused."""
    try:
        return cmd(text)
    except Exception as error:  # bf6live raises on {"ok": false}
        return {"ok": False, "error": str(error)}


def read(entity):
    return cmd(f"light read {entity}")


def wait_on(entity, want, seconds=1.0):
    """Seconds until the light reads `want`, or None."""
    began = time.perf_counter()
    while time.perf_counter() - began < seconds:
        if read(entity)["on"] == want:
            return time.perf_counter() - began
        time.sleep(0.005)
    return None


def film_light(item):
    for light in cmd("film light list")["lights"]:
        if light["item"] == item:
            return light
    return None


def held(item):
    for one in cmd("light state")["held"]:
        if one["item"] == item:
            return one
    return None


def mean():
    r = cmd("frame stats")
    return (r["r"] + r["g"] + r["b"]) / 3


def playhead(frame):
    cmd(f"film playhead {frame}")


def add(entity):
    item = cmd(f"film light add {entity}")["item"]
    added.append(item)
    return item


def remove(item):
    try_cmd(f"film light remove {item}")
    if item in added:
        added.remove(item)


state0 = cmd("film state")
fps = state0["fps"]
start_playhead = state0["playhead"]
all_lights = cmd("light list 40 200")
print(f"lights: {all_lights['count']} in {all_lights['ms']} ms, by kind {all_lights['by_kind']}")
check("light list: the level's lights are found and read fast", all_lights["count"] > 100 and all_lights["ms"] < 20,
      f"{all_lights['count']} in {all_lights['ms']} ms")
near = all_lights["lights"]
lamps_on = [l for l in near if l["kind"] == "lamp" and l["on"]]
fading = next((l for l in lamps_on if l["fades"]), None)
plain = next((l for l in lamps_on if not l["fades"]), None)
raw = next((l for l in near if l["kind"] in ("sphere", "spot") and l["on"] and l["distance"] > 1.5), None)
print("fading lamp", fading and fading["entity"], "plain lamp", plain and plain["entity"], "raw", raw and raw["entity"])
lamp = fading or plain

try:
    if "k" in PHASES and lamp:
        L = add(lamp["entity"])
        # The keeper looks for a new light within a few ms; until then the film says nothing of it.
        light = film_light(L)
        first = dict(light)
        began = time.perf_counter()
        while not light["looked"] and time.perf_counter() - began < 0.5:
            time.sleep(0.002)
            light = film_light(L)
        looked_after = time.perf_counter() - began
        check("film light add: until the keeper looked, the light is neither found nor missing",
              first["looked"] or not first["found"], str(first))
        check("film light add: the lamp is the film's, found where the level has it, within 0.1 s",
              light["looked"] and light["found"] and light["kind"] == "lamp" and light["keys"] == [] and light["here"] == -1 and
              looked_after < 0.1, f"{looked_after:.4f} s, {light}")
        refused = try_cmd(f"film light add {lamp['entity']}")
        check("film light add: the same lamp twice is refused", not refused["ok"] and "already" in refused["error"], refused["error"])
        cmd(f"film light key {L} off 60")
        cmd(f"film light key {L} on 120")
        light = film_light(L)
        check("film light key: two keys with their switches", light["keys"] == [[60, 0], [120, 1]], str(light["keys"]))
        refused = try_cmd(f"film light key {L} on 120")
        check("film light key: keyed so already is refused", not refused["ok"] and "already" in refused["error"], refused["error"])
        playhead(30)
        time.sleep(0.3)
        check("scrub before the first key: the lamp is as the level has it, not held",
              read(lamp["entity"])["on"] and film_light(L)["here"] == -1 and not film_light(L)["held"])
        before = mean()
        playhead(90)
        took = wait_on(lamp["entity"], False)
        check("scrub into the off key: the lamp goes off at once", took is not None and took < 0.25, f"{took}")
        time.sleep(0.25)
        off_mean = mean()
        light = film_light(L)
        check("film light list: held, here 0, the level's state kept", light["held"] and light["here"] == 0 and light["own"],
              str(light))
        playhead(150)
        took = wait_on(lamp["entity"], True)
        check("scrub past the on key: on again at once", took is not None and took < 0.25, f"{took}")
        time.sleep(0.25)
        on_mean = mean()
        print(f"  picture mean: level's {before:.4f}, off {off_mean:.4f}, on {on_mean:.4f}")
        gave = cmd("light state")["give_backs"]
        playhead(90)
        wait_on(lamp["entity"], False)
        playhead(10)
        took = wait_on(lamp["entity"], True)
        check("scrub back before the first key: given back to the level's state", took is not None and took < 0.25 and
              cmd("light state")["give_backs"] > gave and not film_light(L)["held"], f"{took}")

    if "p" in PHASES and lamp:
        L = next((i for i in added), None) or add(lamp["entity"])
        if not film_light(L)["keys"]:
            cmd(f"film light key {L} off 60")
            cmd(f"film light key {L} on 120")
        playhead(30)
        time.sleep(0.3)
        cmd("film play")
        began = time.perf_counter()
        went_off = went_on = None
        while time.perf_counter() - began < 3.0:
            on = read(lamp["entity"])["on"]
            now = time.perf_counter() - began
            if went_off is None and not on:
                went_off = now
            if went_off is not None and went_on is None and on:
                went_on = now
                break
            time.sleep(0.003)
        cmd("film stop")
        want_off, want_on = (60 - 30) / fps, (120 - 30) / fps
        check("play: off at its key", went_off is not None and abs(went_off - want_off) < 0.12,
              f"{went_off} s, key at {want_off:.3f} s")
        check("play: on again at its key", went_on is not None and abs(went_on - want_on) < 0.12,
              f"{went_on} s, key at {want_on:.3f} s")
        state = cmd("light state")
        check("play: no call into the game failed", state["failed"] == 0 and state["lost"] == 0, str(state["error"]))
        playhead(10)
        wait_on(lamp["entity"], True)

    if "f" in PHASES and lamp:
        L = next((i for i in added), None) or add(lamp["entity"])
        if not film_light(L)["keys"]:
            cmd(f"film light key {L} off 60")
            cmd(f"film light key {L} on 120")
        playhead(30)
        cmd("time freeze")
        time.sleep(1.5)
        # The game's eye adapts in real time even in a frozen world, so the picture is read as a short
        # series (the lamp's own light is a small part of it): what it was, and its darkest/lightest soon
        # after each switch.
        before = [mean() for _ in range(3)]
        playhead(90)
        took = wait_on(lamp["entity"], False)
        off_series = []
        for _ in range(4):
            time.sleep(0.2)
            off_series.append(mean())
        check("frozen world: the lamp goes off at the key", took is not None and took < 0.3, f"{took}")
        playhead(150)
        took = wait_on(lamp["entity"], True)
        on_series = []
        for _ in range(4):
            time.sleep(0.2)
            on_series.append(mean())
        check("frozen world: and on again", took is not None and took < 0.3, f"{took}")
        print(f"  frozen picture mean: before {[round(m, 4) for m in before]}, after off {[round(m, 4) for m in off_series]}, "
              f"after on {[round(m, 4) for m in on_series]}")
        playhead(10)
        wait_on(lamp["entity"], True)
        cmd("time resume")

    if "r" in PHASES and raw:
        R = add(raw["entity"])
        cmd(f"film light key {R} off 60")
        playhead(30)
        time.sleep(0.3)
        before = mean()
        playhead(90)
        took = wait_on(raw["entity"], False)
        time.sleep(0.25)
        off_mean = mean()
        check(f"raw light ({raw['kind']}): off at its key", took is not None and took < 0.25, f"{took}")
        playhead(10)
        took = wait_on(raw["entity"], True)
        time.sleep(0.25)
        back_mean = mean()
        check(f"raw light ({raw['kind']}): given back on before its key", took is not None and took < 0.25, f"{took}")
        print(f"  raw light picture mean: on {before:.4f}, off {off_mean:.4f}, given back {back_mean:.4f}")
        remove(R)

    if "m" in PHASES:
        in_film = {tuple(round(c, 2) for c in light["position"]) for light in cmd("film light list")["lights"]}
        many = [l for l in lamps_on if tuple(round(c, 2) for c in l["position"]) not in in_film][:12]
        items = [add(l["entity"]) for l in many]
        for item in items:
            cmd(f"film light key {item} off 60")
        playhead(30)
        time.sleep(0.3)
        before = mean()
        state = cmd("light state")
        playhead(90)
        began = time.perf_counter()
        while time.perf_counter() - began < 1.0:
            if not any(read(l["entity"])["on"] for l in many):
                break
            time.sleep(0.01)
        took = time.perf_counter() - began
        time.sleep(0.2)
        off_mean = mean()
        after = cmd("light state")
        check(f"many lamps: all {len(many)} off at the key", not any(read(l["entity"])["on"] for l in many) and took < 0.5,
              f"{took:.3f} s, {after['batches'] - state['batches']} calls into the game")
        playhead(10)
        time.sleep(0.5)
        back = [read(l["entity"])["on"] for l in many]
        check(f"many lamps: all {len(many)} given back", all(back), str(back))
        print(f"  many lamps picture mean: on {before:.4f}, off {off_mean:.4f}")
        for item in items:
            remove(item)

    if "g" in PHASES and lamp:
        L = next((i for i in added), None) or add(lamp["entity"])
        if not film_light(L)["keys"]:
            cmd(f"film light key {L} off 60")
            cmd(f"film light key {L} on 120")
        playhead(90)
        wait_on(lamp["entity"], False)
        time.sleep(0.4)
        fights = film_light(L)["fights"]
        cmd(f"light set {lamp['entity']} on")   # as the level's own script would
        back_off = None
        began = time.perf_counter()
        while time.perf_counter() - began < 2.0:
            if not read(lamp["entity"])["on"]:
                back_off = time.perf_counter() - began
                break
            time.sleep(0.005)
        check("a fight: the level switches the held lamp on, the film switches it off again",
              back_off is not None and back_off < 0.8 and film_light(L)["fights"] == fights + 1,
              f"{back_off} s, fights {film_light(L)['fights']}")
        cmd(f"film light use {L} off")
        took = wait_on(lamp["entity"], True)
        check("use off: the film lets go, the lamp is the level's again", took is not None and not film_light(L)["held"] and
              not film_light(L)["used"], f"{took}")
        cmd(f"film light use {L} on")
        took = wait_on(lamp["entity"], False)
        check("use on: held by the film again", took is not None and film_light(L)["held"], f"{took}")
        cmd(f"film light remove {L}")
        added.remove(L)
        took = wait_on(lamp["entity"], True)
        check("remove: the lamp goes back to the level's state", took is not None and held(L) is None, f"{took}")
        cmd("ui run undo")
        time.sleep(0.3)
        undone = film_light(L)
        took = wait_on(lamp["entity"], False)
        check("undo of the remove: the light is the film's again, off at the playhead",
              undone is not None and took is not None, f"{undone and undone['keys']}, {took}")
        if undone is not None:
            added.append(L)
finally:
    for item in list(added):
        remove(item)
    try_cmd("film stop")
    try_cmd("time resume") if "f" in PHASES else None
    playhead(start_playhead)
    time.sleep(0.5)
    state = cmd("light state")
    for l in ([lamp] if lamp else []) + ([raw] if raw else []):
        print(f"  {l['entity']} ends {'on' if read(l['entity'])['on'] else 'off'} (the level had it on)")
    print(f"light state: switches {state['switches']}, give-backs {state['give_backs']}, calls {state['batches']}, "
          f"failed {state['failed']}, lost {state['lost']}, held {len(state['held'])}")
    check("the end: nothing held, no call failed", len(state["held"]) == 0 and state["failed"] == 0, state["error"])

print("ALL PASS" if not fails else f"{len(fails)} FAILED: {fails}")
sys.exit(1 if fails else 0)
