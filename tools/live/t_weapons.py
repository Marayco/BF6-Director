"""Live check of an actor's weapon (core/weapon_names.h, plugin/weapons.cpp).

Usage: py -3 tools/live/t_weapons.py <pid> [kind number, stage kinds; 0 by default]
  Adds a throwaway actor ahead of the camera (`ui run add-actor-here:<kind>`) and checks, each by what
  his soldier is read to carry and hold afterwards:
    kit       what his kit gave him is read (a primary weapon)
    rifle     `actor weapon <item> m250`: he holds an M250, in the place of his kit's primary weapon
    other     `actor weapon <item> p90`: a P90 in the M250's place
    pistol    `actor weapon <item> g22`: he carries a G22 and his primary weapon is gone, so he holds the pistol
    knife     `actor weapon <item> combatknife`: only the knife is left
    unarmed   `actor weapon <item> none`: he carries no weapon
    rearm     `actor weapon <item> hk433`: an HK433 again after empty hands
    own       `actor weapon <item> kit`: he carries what his kit gave him, as it was read first
    film      the film says what was asked (`actor weapon <item>`), and undo takes the last choice back
    given back  once the actor is removed his soldier loses the film's weapon again
    remade    `actor recast` to his own kind makes his soldier anew: the film's weapon is handed to the new one
  `frame save wpn-<step>` for the pictures (the game's own frames).
Removes the actor it added (`ui run remove-actor:<item>`). Exits 1 when a check fails."""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bf6live import Plugin, PluginError  # noqa: E402

if len(sys.argv) < 2:
    print(__doc__)
    sys.exit(2)
PID = int(sys.argv[1])
KIND = int(sys.argv[2]) if len(sys.argv) > 2 else 0
p = Plugin(PID)
fails = []


def check(name, ok, detail=""):
    print(("PASS " if ok else "FAIL ") + name + (f"  ({detail})" if detail else ""), flush=True)
    if not ok:
        fails.append(name)


def wait_for(pred, secs, every=0.25):
    t0 = time.perf_counter()
    while time.perf_counter() - t0 < secs:
        r = pred()
        if r:
            return r
        time.sleep(every)
    return None


def actors():
    return {a["item"]: a for a in p.command("actor list")["actors"]}


def soldier_of(item):
    a = actors().get(item)
    return int(a["id"], 16) if a else 0


def carried(item):
    s = soldier_of(item)
    if not s:
        return None
    try:
        return sorted(c["label"] for c in p.command(f"weapon of {s:#x}")["carries"] if c["weapon"])
    except PluginError:
        return None


def holds(item):
    return p.command(f"actor weapon {item}")["carries_label"]


def ask(item, words, want_holds, secs=12.0):
    t0 = time.perf_counter()
    p.command(f"actor weapon {item} {words}")
    ok = wait_for(lambda: holds(item) == want_holds, secs)
    return bool(ok), time.perf_counter() - t0


before = set(actors())
p.command(f"ui run add-actor-here:{KIND}")
item = wait_for(lambda: next(iter(set(actors()) - before), None), 15.0)
if not item:
    print("FAIL no actor was added (spawner busy?)")
    sys.exit(1)
print(f"actor item {item}, soldier {soldier_of(item):#x}", flush=True)
try:
    own = wait_for(lambda: carried(item), 10.0) or []
    own_holds = holds(item)
    check("kit", bool(own) and bool(own_holds), f"carries {own}, holds {own_holds}")

    ok, secs = ask(item, "m250", "M250")
    now = carried(item) or []
    check("rifle", ok and "M250" in now and len(now) == len(own), f"{secs:.1f} s, carries {now}")
    p.command("frame save wpn-rifle")

    ok, secs = ask(item, "p90", "P90")
    now = carried(item) or []
    check("other", ok and "M250" not in now, f"{secs:.1f} s, carries {now}")

    ok, secs = ask(item, "g22", "G22")
    now = carried(item) or []
    check("pistol", ok and "P90" not in now and "G22" in now, f"{secs:.1f} s, carries {now}")
    p.command("frame save wpn-pistol")

    ok, secs = ask(item, "combatknife", "CombatKnife")
    now = carried(item) or []
    check("knife", ok and now == ["CombatKnife"], f"{secs:.1f} s, carries {now}")
    p.command("frame save wpn-knife")

    ok, secs = ask(item, "none", "")
    now = carried(item)
    check("unarmed", ok and now == [], f"{secs:.1f} s, carries {now}")
    p.command("frame save wpn-unarmed")

    ok, secs = ask(item, "hk433", "HK433")
    now = carried(item) or []
    check("rearm", ok and now == ["HK433"], f"{secs:.1f} s, carries {now}")

    said = p.command(f"actor weapon {item}")
    p.command("ui run undo")   # the editor takes it in its next frame
    wait_for(lambda: p.command(f"actor weapon {item}")["label"] == "Unarmed", 3.0, 0.1)
    undone = p.command(f"actor weapon {item}")
    check("film", said["label"] == "HK433" and undone["label"] == "Unarmed", f"said {said['label']}, after undo {undone['label']}")
    wait_for(lambda: carried(item) == [], 8.0)

    t0 = time.perf_counter()
    p.command(f"actor weapon {item} kit")
    ok = wait_for(lambda: carried(item) == own, 20.0)
    check("own", bool(ok) and holds(item) == own_holds, f"{time.perf_counter() - t0:.1f} s, carries {carried(item)}, kit gave {own}")
    p.command("frame save wpn-own")

    # A soldier made anew comes with his kit's weapon: the film's is handed to the new one.
    ok, secs = ask(item, "m250", "M250")
    old = soldier_of(item)
    try:
        p.command(f"actor recast {item} {KIND + 1}")
        new = wait_for(lambda: (lambda s: s if s and s != old else None)(soldier_of(item)), 20.0)
        got = bool(new) and bool(wait_for(lambda: holds(item) == "M250", 15.0))
        check("remade", got, f"soldier {old:#x} -> {(new or 0):#x}, holds {holds(item)}")
    except PluginError as e:
        check("remade", False, str(e))
finally:
    # The actor goes (an undone recast lets go of his soldier for a moment, so `actor list` cannot
    # say that he is gone: the film does, which knows no weapon of an item that is no actor).
    def gone():
        try:
            p.command(f"actor weapon {item}")
            return False
        except PluginError:
            return True

    last = soldier_of(item)
    p.command(f"ui run remove-actor:{item}")
    check("removed", bool(wait_for(gone, 5.0)))

    # His soldier is nobody's now: what the film handed him goes, his kit's own comes back (or he has
    # left the level, taken away as a spare).
    def own_again():
        try:
            return "M250" not in [c["label"] for c in p.command(f"weapon of {last:#x}")["carries"] if c["weapon"]]
        except PluginError:
            return True

    if last:
        check("given back", bool(wait_for(own_again, 15.0)))
    state = p.command("weapon state")
    print(f"keeper: given {state['given']}, taken {state['taken']}, failed {state['failed']}, note {state['note']!r}")

print("ALL PASSED" if not fails else "FAILED: " + ", ".join(fails))
sys.exit(1 if fails else 0)
