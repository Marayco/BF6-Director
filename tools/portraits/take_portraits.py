"""Takes the pictures of the kinds of soldier for "Select your actor", in the running game.

    py -3.12 tools/portraits/take_portraits.py [--pid N] [--only 3,7] [--spot X Y Z] [--facing DEG]
    py -3.12 tools/portraits/take_portraits.py --again [--only 3,7]

The second form takes nothing new: it cuts the cards again from the frames the last run left in
build/live/shots, as the cut-out is now (after a change to cutout.py). It needs the game only
when that run kept no list of its kinds there (portraits-kinds.json).

The game runs a level with the plugin in it and the free camera on. For every kind the level can
make (the plugin's `stage kinds`), one after another:

  1. an actor of the kind is added as + adds one (`ui run add-actor-here:<n>`), or the one an
     earlier run left in the film is taken again, stood on the spot and turned the given way
     (`actor mark`, `actor face`);
  2. the free camera goes in front of him and the world is frozen;
  3. frames of the game's own picture are saved (`frame save`: the frame the game presents,
     never the screen): him as the game draws him; then, without ambient occlusion, reflections
     and bloom, which reach past his outline, the view with him and without him (`actor hide`),
     twice in turn, because leaves shimmer by themselves from one frame to the next;
  4. he is cut out of those (cutout.py), put in front of a studio's wall and saved as
     assets/portraits/<the kit's name>.png, which the build packs into the plugin
     (scripts/pack-portraits.ps1);
  5. he is parked out of the way, hidden. The actors stay in the film; a new film or the plugin's
     leaving takes them away.

The spot and the way he faces are for the light: the defaults are a place in the yard of the
campaign's first level where the low sun is in front of him and a little to his side. The camera
is left at the last picture's place; the look and the world's time are put back as they were.

Needs numpy and Pillow. Prints one line a kind; the frames are in build/live/shots, a sheet of
all the cut-outs at the frame's scale in build/live/shots/portraits-sheet.png.
"""

from __future__ import annotations

import argparse
import json
import math
import os
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cutout  # noqa: E402
from PIL import Image  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOL = os.path.join(ROOT, "build", "tool", "bf6d.exe")
SHOTS = os.path.join(ROOT, "build", "live", "shots")   # where the plugin saves frames
KINDS = "portraits-kinds.json"                  # in SHOTS: the kinds of the last run, for --again
PLAIN = ("occlusion", "reflections", "bloom")   # what reaches past his outline in the picture
TURNS = 2                                       # frames with him and frames without, taken in turn

pid = ""


def cmd(*words) -> dict:
    """One command to the plugin, and its reply."""
    done = subprocess.run([TOOL, "cmd", "--pid", pid, *[str(word) for word in words]], capture_output=True, text=True)
    lines = done.stdout.strip().splitlines()
    try:
        return json.loads(lines[-1])
    except (IndexError, ValueError):
        return {"ok": False, "error": done.stdout.strip() or done.stderr.strip()}


def must(reply: dict, what: str) -> dict:
    if not reply.get("ok"):
        raise SystemExit(f"{what}: {reply.get('error', reply)}")
    return reply


def wait_for(found, seconds: float, step: float = 0.2):
    """What `found` returns once it returns something, or None when the time is up."""
    until = time.time() + seconds
    while time.time() < until:
        value = found()
        if value:
            return value
        time.sleep(step)
    return None


def actors() -> list:
    return cmd("actor", "list").get("actors") or []


def floor(x: float, y: float, z: float) -> float:
    """The height of the ground under a place, or the height given when the game tells of none."""
    reply = cmd("ground", "below", f"{x:.4f}", f"{y + 1.0:.4f}", f"{z:.4f}")
    return float(reply["y"]) if reply.get("ok") and "y" in reply else y


def kit_name(kit: str) -> str:
    return kit.replace("\\", "/").rsplit("/", 1)[-1]


def actor_of_kind(kind_id: str, film: list, made: list):
    """The film's actor whose soldier was made of this kind, or None: `film` is the plugin's
    `actor list`, `made` its `stage made`. A second run takes the same soldiers again; of several
    the last one added, which the last run parked on the kind's own place."""
    of_kind = {soldier["client"] for soldier in made if soldier.get("kind") == kind_id}
    mine = [actor["item"] for actor in film if actor.get("id") in of_kind]
    return max(mine) if mine else None


def cut_card(stem: str, name: str, out: str) -> dict:
    """One soldier's card from the frames a run saved of him: <stem>-a.png (him as the game drew
    him) and, taken in turn, <stem>-m0.png.. (with him) and <stem>-b0.png.. (without). Saved as
    <out>/<name>.png. Says how it went, as `take` does."""
    shown = stem + "-a.png"
    with_him = [f"{stem}-m{turn}.png" for turn in range(TURNS)]
    without_him = [f"{stem}-b{turn}.png" for turn in range(TURNS)]
    lost = [path for path in (shown, *with_him, *without_him) if not os.path.isfile(path)]
    if lost:
        return {"name": name, "ok": False, "why": "a frame is not there: " + os.path.basename(lost[0])}
    result = {"name": name, "ok": False}
    try:
        alpha = cutout.matte([cutout.frame(path) for path in with_him], [cutout.frame(path) for path in without_him])
        picture = cutout.frame(shown)
        covered = float((alpha > 0.5).mean())
        cutout.card(picture, alpha).save(os.path.join(out, name + ".png"))
        result.update({"ok": True, "covered": covered, "big": cutout.cut(picture, alpha)})
        if not 0.04 <= covered <= 0.45:
            result["why"] = f"he covers {covered:.0%} of the frame: look at his picture"
    except ValueError as problem:
        result["why"] = str(problem)
    return result


def take(kind: dict, spot, facing: float, out: str) -> dict:
    name = kit_name(kind["kit"])
    forward = (-math.sin(math.radians(facing)), -math.cos(math.radians(facing)))
    item = actor_of_kind(kind.get("id"), actors(), cmd("stage", "made").get("made") or [])
    if item is None:
        # He is made behind the spot as the picture's camera sees it: the making camera looks at
        # that place from in front of the spot, and + puts a new actor in the middle of its picture.
        cmd("fly", "fov", 55)
        cmd("fly", "to", f"{spot[0] + forward[0] * 5.0:.4f}", f"{spot[1] + 1.5:.4f}", f"{spot[2] + forward[1] * 5.0:.4f}",
            f"{math.atan2(forward[0], forward[1]):.4f}", "-0.05", "0")
        time.sleep(0.4)
        before = {actor["item"] for actor in actors()}
        # The plugin takes away by itself a soldier no actor has: it is asked when it is free.
        wait_for(lambda: not cmd("stage", "made").get("busy", False), 20.0)
        must(cmd("ui", "run", f"add-actor-here:{kind['kind']}"), f"{name}: add-actor-here")
        new = wait_for(lambda: [actor for actor in actors() if actor["item"] not in before], 20.0)
        if not new:
            return {"name": name, "ok": False, "why": "no actor came: " + str(cmd("stage", "made").get("note", ""))}
        item = new[0]["item"]
    else:
        cmd("actor", "show", item)   # one of an earlier run, parked out of the picture
    must(cmd("actor", "mark", item, f"{spot[0]:.4f}", f"{spot[1]:.4f}", f"{spot[2]:.4f}"), f"{name}: mark")
    must(cmd("actor", "face", item, f"{facing:.2f}"), f"{name}: face")

    def standing():
        mine = [actor for actor in actors() if actor["item"] == item]
        near = mine and math.dist((mine[0]["x"], mine[0]["z"]), (spot[0], spot[2])) < 0.08
        return mine[0] if near else None

    there = wait_for(standing, 10.0)
    if not there:
        return {"name": name, "ok": False, "item": item, "why": "he did not come to the spot"}
    time.sleep(2.5)   # to come to rest, and to turn
    there = standing() or there
    heading = float(there["heading"])
    ahead = (-math.sin(heading), -math.cos(heading))
    feet = (there["x"], there["y"], there["z"])
    camera = (feet[0] + ahead[0] * 2.4, feet[1] + 1.45, feet[2] + ahead[1] * 2.4)
    aim = (feet[0] - camera[0], feet[1] + 1.30 - camera[1], feet[2] - camera[2])
    yaw = math.atan2(-aim[0], -aim[2])
    pitch = math.atan2(aim[1], math.hypot(aim[0], aim[2]))
    cmd("fly", "to", *[f"{value:.4f}" for value in camera], f"{yaw:.4f}", f"{pitch:.4f}", "0")
    cmd("fly", "fov", 30)
    time.sleep(0.9)

    stem = f"portrait-{kind['kind']:02d}"
    cmd("time", "freeze")
    time.sleep(0.5)
    shown = cmd("frame", "save", stem + "-a")
    for knob in PLAIN:
        cmd("look", "set", knob, 0)
    time.sleep(0.6)
    # With him and without him, in turn: leaves shimmer from frame to frame in a frozen world
    # too, and a single pair of frames takes a patch of them for a part of him now and then.
    saved = [shown]
    for turn in range(TURNS):
        if turn:
            cmd("actor", "show", item)
            time.sleep(0.7)
        saved.append(cmd("frame", "save", f"{stem}-m{turn}"))
        cmd("actor", "hide", item)
        time.sleep(0.7)
        saved.append(cmd("frame", "save", f"{stem}-b{turn}"))
    for knob in PLAIN:
        cmd("look", "set", knob, 1)
    cmd("time", "resume")
    result = {"name": name, "item": item, "ok": False, "feet": feet, "heading": heading}
    if not all(reply.get("ok") for reply in saved):
        result["why"] = "a frame could not be saved: " + str(next(reply.get("error") for reply in saved if not reply.get("ok")))
        return result
    # The frames are where the plugin saved them, under the names asked for: <stem>-a.png and so on.
    result.update(cut_card(os.path.join(os.path.dirname(shown["path"]), stem), name, out))
    return result


def parking(number: int, spot) -> tuple:
    """A kind's own place out of the way: rows of six to the side of the spot, 1.8 m apart."""
    return (spot[0] - 8.0 - 1.8 * (number % 6), spot[2] - 6.0 + 1.8 * (number // 6))


def park(item: int, number: int, spot) -> None:
    """Out of the way, hidden (soldiers push each other, drawn or not: each has a place of his own)."""
    x, z = parking(number, spot)
    cmd("actor", "mark", item, f"{x:.4f}", f"{floor(x, spot[1], z):.4f}", f"{z:.4f}")


def sheet(pictures: list, path: str) -> None:
    """Every cut-out at the frame's scale, six in a row, to look them over."""
    if not pictures:
        return
    wide, high = pictures[0][1].size
    across = 6
    rows = (len(pictures) + across - 1) // across
    page = Image.new("RGB", (wide * across // 2, high * rows // 2), (12, 12, 12))
    for index, (_, big) in enumerate(pictures):
        page.paste(big.resize((wide // 2, high // 2), Image.LANCZOS), ((index % across) * (wide // 2), (index // across) * (high // 2)))
    page.save(path)


def again(kinds: list, only: set, out: str) -> int:
    """The cards cut again from the frames the last run left, as the cut-out is now."""
    wanted = [kind for kind in kinds if not only or kind["kind"] in only]
    taken, failed, pictures = 0, [], []
    for kind in wanted:
        result = cut_card(os.path.join(SHOTS, f"portrait-{kind['kind']:02d}"), kit_name(kind["kit"]), out)
        note = f" ({result['why']})" if result.get("why") else ""
        if result["ok"]:
            taken += 1
            pictures.append((result["name"], result["big"]))
            print(f"{kind['kind']:2d} {result['name']}: cut again, {result['covered']:.0%} of the frame{note}", flush=True)
        else:
            failed.append(result["name"])
            print(f"{kind['kind']:2d} {result['name']}: NOT cut{note}", flush=True)
    sheet(pictures, os.path.join(SHOTS, "portraits-sheet.png"))
    print("sheet:", os.path.join(SHOTS, "portraits-sheet.png"))
    print(f"{taken} of {len(wanted)} pictures in {out}" + (f"; not cut: {', '.join(failed)}" if failed else ""))
    return 1 if failed else 0


def main() -> int:
    global pid
    parser = argparse.ArgumentParser(description="Take the catalog's pictures in the running game.")
    parser.add_argument("--pid", default="", help="the game's process (found when left out)")
    parser.add_argument("--only", default="", help="the kinds to take, by their number in `stage kinds`: 3,7,12")
    parser.add_argument("--spot", nargs=3, type=float, default=[-972.0, 199.105, 170.0], metavar=("X", "Y", "Z"),
                        help="where each one stands for his picture")
    parser.add_argument("--facing", type=float, default=50.0, help="the way he faces there, in degrees, as `actor face` takes it")
    parser.add_argument("--out", default=os.path.join(ROOT, "assets", "portraits"), help="where the pictures go")
    parser.add_argument("--again", action="store_true",
                        help="cut the cards again from the frames the last run left, taking no new ones "
                             "(after a change to the cut-out; the game is needed only when that run kept no list of its kinds)")
    args = parser.parse_args()
    only = {int(number) for number in args.only.split(",") if number.strip()}
    os.makedirs(args.out, exist_ok=True)

    listed = os.path.join(SHOTS, KINDS)
    if args.again and os.path.isfile(listed):
        with open(listed, encoding="utf-8") as file:
            return again(json.load(file), only, args.out)

    pid = args.pid
    if not pid:
        found = subprocess.run([TOOL, "status"], capture_output=True, text=True).stdout.strip().splitlines()
        state = json.loads(found[-1]) if found else {}
        if not state.get("loaded"):
            raise SystemExit("the game is not running with the plugin in it (bf6 play)")
        pid = str(state["pid"])
    if not args.again and not must(cmd("fly", "state"), "fly state").get("flying"):
        raise SystemExit("the free camera is off: the editor has to be up")

    kinds = cmd("stage", "kinds")
    if not kinds.get("read"):
        cmd("stage", "refresh")
        kinds = wait_for(lambda: (lambda reply: reply if reply.get("read") else None)(cmd("stage", "kinds")), 30.0) or {}
    kinds = kinds.get("kinds") or []
    if not kinds:
        raise SystemExit("the level lists no kinds of soldier (stage kinds)")
    # The kinds by number, kept beside the frames: so they can be cut again without the game.
    os.makedirs(SHOTS, exist_ok=True)
    with open(listed, "w", encoding="utf-8") as file:
        json.dump([{"kind": kind["kind"], "kit": kind["kit"]} for kind in kinds], file, indent=1)
    if args.again:
        return again(kinds, only, args.out)
    wanted = [kind for kind in kinds if not only or kind["kind"] in only]

    spot = (args.spot[0], floor(*args.spot), args.spot[2])
    look = {knob["name"]: knob["value"] for knob in cmd("look", "state").get("knobs") or []}
    fov = cmd("fly", "state").get("fov", 55)
    frozen = bool(cmd("time", "state").get("frozen"))
    if frozen:
        cmd("time", "resume")   # a soldier made in a world that holds still is not drawn
    cmd("look", "set", "grain", 0)

    taken, failed, pictures = 0, [], []
    shots = ""
    try:
        for kind in wanted:
            result = take(kind, spot, args.facing, args.out)
            if "item" in result:
                park(result["item"], kind["kind"], spot)
            note = f" ({result['why']})" if result.get("why") else ""
            if result["ok"]:
                taken += 1
                pictures.append((result["name"], result["big"]))
                print(f"{kind['kind']:2d} {result['name']}: taken, {result['covered']:.0%} of the frame{note}", flush=True)
            else:
                failed.append(result["name"])
                print(f"{kind['kind']:2d} {result['name']}: NOT taken{note}", flush=True)
    finally:
        for knob in ("grain", *PLAIN):
            if knob in look:
                cmd("look", "set", knob, look[knob])
        cmd("fly", "fov", fov)
        cmd("time", "freeze" if frozen else "resume")
        probe = cmd("frame", "save", "portraits-last")
        shots = os.path.dirname(probe.get("path", "")) if probe.get("ok") else ""
    if shots:
        sheet(pictures, os.path.join(shots, "portraits-sheet.png"))
        print("sheet:", os.path.join(shots, "portraits-sheet.png"))
    print(f"{taken} of {len(wanted)} pictures in {args.out}" + (f"; not taken: {', '.join(failed)}" if failed else ""))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
