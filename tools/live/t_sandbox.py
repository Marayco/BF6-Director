"""Live check of sandbox mode (plugin/sandbox.h), in the running campaign with the director flying.

    py -3 -I tools/live/t_sandbox.py <pid> [height] [far x y z]

It starts a take in first person (the world runs, no editor is drawn), drops the person's soldier
from `height` metres (35: more than his whole health without the net) and reads that he lives and
that the hit was made good; with `far x y z` it then stands him there for 12 s and reads that the
mission goes on. The take is stopped and undone at the end. The person's soldier is moved about:
run it in a test game, never in a scene someone is working in.
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bf6live import Plugin  # noqa: E402

failed = []


def check(name, ok, detail=""):
    print(("ok    " if ok else "FAIL  ") + name + (f"  ({detail})" if detail else ""))
    if not ok:
        failed.append(name)


def main():
    p = Plugin(int(sys.argv[1]))
    height = float(sys.argv[2]) if len(sys.argv) > 2 else 35.0
    far = [float(v) for v in sys.argv[4:7]] if len(sys.argv) >= 7 and sys.argv[3] == "far" else None

    soldiers = p.command("actor soldiers")["soldiers"]
    own = next(s for s in soldiers if s["player"])
    via = next(s for s in soldiers if not s["player"] and not s["made"])["id"]
    home = (own["x"], own["y"], own["z"])

    state = p.command("sandbox tick")
    for _ in range(40):
        if int(state["soldier"], 16):
            break
        time.sleep(1)
        state = p.command("sandbox tick")
    check("soldier: the person's server soldier is known", int(state["soldier"], 16) != 0, state["note"])
    check("fence: the level's fences are known", state["areas"] > 0, f"{state['areas']} areas")
    check("fence: the one the person stands in is wide", p.command("area")["wide"] >= 1)
    check("health: kept at the reserve", state["health"] >= 100000 and state["whole"] <= 10000,
          f"{state['health']:.0f} of {state['whole']:.0f}")
    hits = state["hits"]
    taken = state["taken"]

    film = p.command("film state")
    reply = p.command("record start")
    check("take: recording in first person", reply.get("ok", False), str(reply.get("error", "")))
    try:
        time.sleep(1.5)
        check("take: the world runs", p.command("time state")["value"] > 0.5)
        reply = p.command(f"stage own {via} {home[0]} {home[1] + height} {home[2]}")
        check("fall: the person's soldier is lifted", reply.get("ok", False), str(reply.get("error", "")))
        lifted = time.time()
        state = p.command("sandbox")
        while state["hits"] == hits and time.time() - lifted < 12:
            time.sleep(0.25)
            state = p.command("sandbox")
        landed = time.time() - lifted
        time.sleep(0.6)
        state = p.command("sandbox")
        check("fall: the hit was seen and made good", state["hits"] > hits and state["health"] >= 100000,
              f"after {landed:.1f} s: hits {state['hits'] - hits}, took {state['taken'] - taken:.0f}, health {state['health']:.0f}")
        check("fall: more than his whole health, and he lives", state["taken"] - taken > state["whole"] or height < 30,
              f"took {state['taken'] - taken:.0f} of {state['whole']:.0f}")
        if far:
            reply = p.command(f"stage own {via} {far[0]} {far[1]} {far[2]}")
            check("far: the person's soldier is stood far off", reply.get("ok", False), str(reply.get("error", "")))
            time.sleep(12)
            picture = p.command("frame stats")
            mean = (picture["r"] + picture["g"] + picture["b"]) / 3
            check("far: the mission goes on (the game's own frame is no black fail screen)", mean > 0.03, f"mean {mean:.3f}")
            check("far: the world still runs", p.command("time state")["value"] > 0.5)
            check("far: the fence is wide", p.command("area")["wide"] >= 1)
            p.command(f"stage own {via} {home[0]} {home[1] + 0.3} {home[2]}")
            time.sleep(1.5)
    finally:
        reply = p.command("record stop")
        check("take: stopped", reply.get("ok", False), str(reply.get("error", "")))
        time.sleep(1.5)
        p.command("ui run undo")
        time.sleep(0.5)
    after = p.command("film state")
    check("film: as it was once the take is undone", after["keys"] == film["keys"] and after["length"] == film["length"])

    reply = p.command("sandbox health off")
    time.sleep(0.3)
    check("off: his own health again", 0 < reply["health"] <= reply["whole"], f"{reply['health']:.0f} of {reply['whole']:.0f}")
    reply = p.command("sandbox health on")
    time.sleep(0.6)
    reply = p.command("sandbox")
    check("on: kept at the reserve again", reply["health"] >= 100000, f"{reply['health']:.0f}")

    print("ALL PASSED" if not failed else f"FAILED: {len(failed)}: " + "; ".join(failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
