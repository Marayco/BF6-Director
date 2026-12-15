"""The editor's pointer work, tried on the editor itself in the UI lab.

Each check starts the lab without a window, has it do what a person does with the mouse and the
keys (its --script), and reads what the film looks like afterwards from the line the lab prints:
the playhead, the keys of the camera in use, how each is eased, and which are picked.

This proves the editor's own code paths with ImGui's real input handling. It does not prove
anything about the game: the lab stands in for it.

    py -3.12 tests/editor_pointer_tests.py

The tests are independent of each other (each lab run is a process of its own, with a fixed time
step a frame), so they run side by side, BF6_TEST_JOBS at a time (3 when it is not set; the build
passes its -TestJobs on), and what each says is printed in the order of the tests.

Where things are is measured off a shot of the lab at this size and scale (bf6-ui-lab --shot).
When the editor's layout changes, take a new shot and put the numbers below right; the first
checks fail clearly when they are off.
"""

from __future__ import annotations

import json
import math
import os
import subprocess
import sys
import tempfile
import threading
import traceback
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LAB = os.path.join(ROOT, "build", "ui", "bf6-ui-lab.exe")
SIZE = "1551x845"
SCALE = "0.8"

# The outliner's key rows: the middle of the first, and how far apart they are.
ROW_X = 100
ROW_Y = 166
ROW_PITCH = 24
ROW_REMOVE_X = 204          # the row's own remove button
KEYS_HEADER = (60, 142)     # "Keys of Camera 1", which folds the list
# The first camera's track on the timeline: its height, where frame 0 is, and a frame's width.
LANE_Y = 671
LANE_X = 233.6
LANE_FRAME = 2.1753
# The Ease choices on the Camera page, left to right.
EASE_Y = 337
EASE_X = {"smooth": 1312, "ease": 1362, "ease-in": 1399, "ease-out": 1432, "linear": 1474, "hold": 1520}
# Settings > Editor: the number at the end of the row of sizes, and the choice "130%".
SIZE_FIELD = (1028, 124)
SIZE_CHOICE_130 = (934, 124)
# Select your actor: the eye at the right end of the chosen one's name, under six rows of cards.
CATALOG_EYE = "440,472"
# Two places on the road of the stand-in picture, a few metres in front of the camera.
GROUND_A = "700,470"
GROUND_B = "900,520"
# The stand-in's soldier is there four frames after he was asked for: these leave one to spare.
ARRIVE = "wait; wait; wait; wait"
# Enter in Select your actor: the kind chosen goes on to be placed.
SELECT = "enter; enter up"
# The kits of the first kinds the stand-in lists, as the game names them.
KITS = [
    "Game/GlacierSP/Kits/Enemies/Assault/PDAISC_Enemy_Assault_SP_Build_Random",
    "Game/GlacierSP/Kits/Enemies/Assault/PDAISC_Enemy_Assault_SP_Build_Random_Flashlight",
    "Game/GlacierSP/Kits/Enemies/Assault/PDAISC_Enemy_Assault_SP_Build_Random_LowVis",
]

checks = 0
failures = 0
_counting = threading.Lock()
_test = threading.local()


def say(text: str) -> None:
    """A line of the test that runs on this thread, printed with the rest of its lines at its turn."""
    lines = getattr(_test, "lines", None)
    if lines is None:
        print(text)
    else:
        lines.append(text)


def check(name: str, condition) -> None:
    global checks, failures
    with _counting:
        checks += 1
        if not condition:
            failures += 1
    if not condition:
        say(f"FAIL {name}")


def row(index: int) -> str:
    return f"{ROW_X},{ROW_Y + ROW_PITCH * index}"


def at(frame: float) -> str:
    return f"{LANE_X + LANE_FRAME * frame:.1f},{LANE_Y}"


def frame_at(x: float) -> int:
    return round((x - LANE_X) / LANE_FRAME)


def lab(script: str, state: str = "camera", size: str = SIZE, scale: str = SCALE) -> dict:
    """Runs the lab through a script and returns what it printed."""
    with tempfile.TemporaryDirectory() as folder:
        shot = os.path.join(folder, "shot.png")
        done = subprocess.run(
            [LAB, "--size", size, "--scale", scale, "--state", state, "--shot", shot, "--script", script],
            capture_output=True, text=True, timeout=120)
    if done.returncode != 0:
        say(f"FAIL the lab ended with {done.returncode} for: {script}\n{done.stderr.strip()}")
        return {}
    return json.loads(done.stdout.strip().splitlines()[-1])


def stale() -> bool:
    """True when a source the lab is built from is newer than the lab."""
    built = os.path.getmtime(LAB)
    for folder in ("src/ui", "src/core", "tools/ui-lab"):
        for name in os.listdir(os.path.join(ROOT, folder)):
            if os.path.getmtime(os.path.join(ROOT, folder, name)) > built:
                return True
    return False


def near(value, wanted: int, slack: int = 1) -> bool:
    return isinstance(value, int) and abs(value - wanted) <= slack


def test_the_key_list() -> None:
    # The film of the "camera" state: keys at 0, 150, 330 and 540, the playhead at 240.
    start = lab("wait")
    check("the film starts with four keys", start.get("keys") == [0, 150, 330, 540])
    check("and the playhead between them", start.get("playhead") == 240)
    check("nothing is picked to begin with", start.get("picked") == [])

    one = lab(f"move {row(2)}; down; up")
    check("a click on a key of the list picks it", one.get("picked") == [330])
    check("and goes to the listed key", one.get("playhead") == 330)
    check("and changes nothing in the film", one.get("keys") == [0, 150, 330, 540])

    twice = lab(f"move {row(2)}; down; up; down; up")
    check("a double click on a key goes to it", twice.get("playhead") == 330)

    more = lab(f"move {row(1)}; down; up; ctrl on; move {row(3)}; down; up; ctrl off")
    check("Ctrl+click adds a key to the picked ones", more.get("picked") == [150, 540])
    check("adding to a selection does not seek", more.get("playhead") == 150)

    fewer = lab(f"move {row(1)}; down; up; ctrl on; move {row(3)}; down; up; move {row(1)}; down; up; ctrl off")
    check("Ctrl+click on a picked key lets it go", fewer.get("picked") == [540])

    run = lab(f"move {row(0)}; down; up; shift on; move {row(2)}; down; up; shift off")
    check("Shift+click picks the run from the last one clicked", run.get("picked") == [0, 150, 330])

    swept = lab(f"move {row(1)}; down; move {row(2)}; move {row(3)}; up")
    check("a press dragged down the list picks what it passes", swept.get("picked") == [150, 330, 540])
    check("without moving the playhead", swept.get("playhead") == 240)

    back = lab(f"move {row(1)}; down; move {row(3)}; move {row(2)}; up")
    check("a sweep that comes back lets go of what it left", back.get("picked") == [150, 330])

    removed = lab(f"move {row(1)}; down; move {row(2)}; up; run unkey")
    check("Delete removes the picked keys", removed.get("keys") == [0, 540])
    check("and nothing stays picked", removed.get("picked") == [])

    undone = lab(f"move {row(1)}; down; move {row(2)}; up; run unkey; run undo")
    check("one undo brings them all back", undone.get("keys") == [0, 150, 330, 540])

    button = lab(f"move {row(1)}; down; move {row(2)}; up; move {ROW_REMOVE_X},{ROW_Y + ROW_PITCH * 2}; wait; down; up")
    check("the remove button of a picked row removes the picked keys", button.get("keys") == [0, 540])

    lone = lab(f"move {row(1)}; down; up; move {ROW_REMOVE_X},{ROW_Y + ROW_PITCH * 2}; wait; down; up")
    check("the remove button of a row that is not picked removes that key alone", lone.get("keys") == [0, 150, 540])

    folded = lab(f"move {KEYS_HEADER[0]},{KEYS_HEADER[1]}; down; up; move {row(1)}; down; up")
    check("a folded list has no rows to click", folded.get("picked") == [])


def test_the_timeline() -> None:
    # Drag from the current marker on the ruler. Reverse direction twice,
    # crossing keys on the lane below without picking or moving any of them.
    drag = "move 756,648; down; move 1050,648; move 442,648"
    for script, target in [(drag, 96), (drag + "; move 1104,648", 400)]:
        result = lab(script + "; up; wait")
        check("the ruler follows the last drag position", near(result.get("playhead"), target))
        check("scrubbing leaves all camera keys in place", result.get("keys") == [0, 150, 330, 540])

    one = lab(f"move {at(330)}; down; up")
    check("a click on a key of the track picks it", one.get("picked") == [330])
    check("and seeks to the exact camera frame", one.get("playhead") == 330)

    # A key is caught a few pixels to either side of it, which is a frame or two away.
    beside = lab(f"move {at(152)}; down; up")
    check("a click beside a key picks it", beside.get("picked") == [150])
    check("the playhead snaps to the key, not the mouse", beside.get("playhead") == 150)
    check("and does not move it", beside.get("keys") == [0, 150, 330, 540])

    nudged = lab(f"move {at(152)}; down; move {at(162)}; up")
    check("a key dragged by its side moves as far as the pointer did", (nudged.get("keys") or [0, 0])[1] == 160)

    empty = lab(f"move {at(400)}; down; up")
    check("a click on an empty place of the track brings the playhead there", near(empty.get("playhead"), 400))
    check("and picks nothing", empty.get("picked") == [])

    let_go = lab(f"move {at(330)}; down; up; move {at(400)}; down; up")
    check("which lets go of what was picked", let_go.get("picked") == [])

    swept = lab(f"move {at(100)}; down; move {at(200)}; move {at(400)}; up")
    check("a drag from an empty place picks the keys it passes", swept.get("picked") == [150, 330])
    check("and leaves the playhead alone", swept.get("playhead") == 240)

    left = lab(f"move {at(400)}; down; move {at(300)}; move {at(100)}; up")
    check("to the left as well", left.get("picked") == [150, 330])

    moved = lab(f"move {at(150)}; down; move {at(170)}; move {at(200)}; up")
    keys = moved.get("keys") or []
    check("a drag of a key moves it in time", len(keys) == 4 and near(keys[1], 200) and keys[2:] == [330, 540])
    check("it stays picked where it went", moved.get("picked") == keys[1:2])
    check("and the playhead stays", moved.get("playhead") == 240)

    both = lab(f"move {at(100)}; down; move {at(400)}; up; move {at(330)}; down; move {at(360)}; move {at(380)}; up")
    keys = both.get("keys") or []
    check("a drag of one of several picked keys moves them together",
          len(keys) == 4 and keys[0] == 0 and near(keys[1], 200) and near(keys[2], 380) and keys[3] == 540
          and keys[2] - keys[1] == 180)
    check("and they stay picked", both.get("picked") == keys[1:3])

    undone = lab(f"move {at(100)}; down; move {at(400)}; up; move {at(330)}; down; move {at(360)}; move {at(380)}; up; run undo")
    check("one undo puts them back", undone.get("keys") == [0, 150, 330, 540])

    narrowed = lab(f"move {at(100)}; down; move {at(400)}; up; move {at(330)}; down; up")
    check("a click on one of several picked keys leaves that one picked", narrowed.get("picked") == [330])
    check("and moves nothing", narrowed.get("keys") == [0, 150, 330, 540])

    added = lab(f"move {at(150)}; down; up; ctrl on; move {at(540)}; down; up; ctrl off")
    check("Ctrl+click on the track adds a key", added.get("picked") == [150, 540])

    blocked = lab(f"move {at(150)}; down; move {at(250)}; move {at(330)}; up")
    check("a key is not dropped on another", (blocked.get("keys") or [])[1:3] != [330, 330]
          and len(blocked.get("keys") or []) == 4)


def test_the_ease() -> None:
    held = lab(f"move {at(100)}; down; move {at(400)}; up; move {EASE_X['hold']},{EASE_Y}; down; up")
    check("an ease chosen on the Camera page goes to the picked keys",
          held.get("eases") == ["smooth", "hold", "hold", "smooth"])
    check("and they stay picked", held.get("picked") == [150, 330])

    one = lab(f"move {EASE_X['linear']},{EASE_Y}; down; up", state="onkey")
    check("with nothing picked it goes to the key the playhead stands on",
          one.get("eases") == ["smooth", "linear", "smooth", "smooth"])

    none = lab(f"move {EASE_X['ease']},{EASE_Y}; down; up")
    check("and to no key when the playhead stands on none", none.get("eases") == ["smooth"] * 4)

    undone = lab(f"move {EASE_X['ease-in']},{EASE_Y}; down; up; run undo", state="onkey")
    check("undo takes an ease back", undone.get("eases") == ["smooth"] * 4)

    shown = lab("wait", state="eased")
    check("the film of the eased state", shown.get("eases") == ["smooth", "ease", "hold", "smooth"])


def test_the_editor_size() -> None:
    # Settings > Editor: the number at the end of the row of sizes.
    field = f"move {SIZE_FIELD[0]},{SIZE_FIELD[1]}; down; up"
    typed = lab(f"{field}; type 87; enter; enter up", state="settings-editor")
    check("a size of one's own is typed as a percentage", typed.get("interface_size") == 0.87)

    low = lab(f"{field}; type 20; enter; enter up", state="settings-editor")
    check("a number below the range is brought to its least", low.get("interface_size") == 0.5)

    left = lab(f"{field}; type 87; move 700,450; down; up", state="settings-editor")
    check("a click elsewhere takes the number as well", left.get("interface_size") == 0.87)

    untouched = lab(f"{field}; enter; enter up", state="settings-editor")
    check("a field left as it was changes nothing", untouched.get("interface_size") == 1.0)

    choice = lab(f"move {SIZE_CHOICE_130[0]},{SIZE_CHOICE_130[1]}; down; up", state="settings-editor")
    check("the choices still choose", choice.get("interface_size") == 1.3)


def test_path_overlay_settings() -> None:
    settings = "run settings; wait; wait"
    for state, prefix, item_of in [("actor-walk-keys", "walk-point", actors), ("vehicle-flight", "drive-point", vehicles)]:
        initial = lab(settings, state=state)
        field = named(initial, "settings:path-overlays")
        point = f"{prefix}:{item_of(initial)[0]['id']}:0:0"
        check(f"{prefix} starts hidden with On selected", named(initial, point)[2] == 0)
        left, top, right, bottom = field

        def choose(share: float) -> str:
            return f"move {left + (right - left) * share:.0f},{(top + bottom) / 2:.0f}; down; up; wait"

        always = lab(f"{settings}; {choose(0.42)}", state=state)
        transparent = lab(f"{settings}; {choose(0.84)}", state=state)
        selected = lab(f"{settings}; {choose(0.84)}; {choose(0.10)}", state=state)
        check(f"On always reveals {prefix}", named(always, point)[2] > 0)
        check(f"On always transparent also reveals {prefix}", named(transparent, point)[2] > 0)
        check(f"switching back to On selected hides {prefix}", named(selected, point)[2] == 0)


def test_pause() -> None:
    # Regression (2026-12-08): N froze the world and held the film with it.
    going = lab("run pause")
    check("N plays the film and leaves the world running", going.get("playing") is True and going.get("frozen") is False)
    paused = lab("run pause; run pause")
    check("N again pauses it, the world still running", paused.get("playing") is False and paused.get("frozen") is False)
    again = lab("run pause; run pause; run pause")
    check("and a third time plays it on", again.get("playing") is True and again.get("frozen") is False)
    check("resuming normal playback leaves Play Cine available", again.get("cinematic") is False)
    cine = lab("run play; run cinematic")
    check("Play Cine starts the camera path during ordinary playback", cine.get("playing") and cine.get("cinematic"))
    stopped = lab("run cinematic; run cinematic")
    check("Stop Cine exits the cinematic", not stopped.get("playing") and not stopped.get("cinematic"))
    button = lab("run play", state="playing")
    check("the play button pauses a playing film as N does", button.get("playing") is False and button.get("frozen") is False)
    # Freezing the world is a binding of its own, and a film plays through a frozen world.
    frozen = lab("run freeze")
    check("freezing the world starts no film", frozen.get("frozen") is True and frozen.get("playing") is False)
    through = lab("run freeze; run pause")
    check("N plays a film through a frozen world, which stays frozen",
          through.get("frozen") is True and through.get("playing") is True)


def actors(result: dict) -> list:
    return result.get("actors") or []


def feet(actor: dict) -> tuple:
    return (actor.get("x", 0.0), actor.get("y", 0.0), actor.get("z", 0.0))


def apart(a: tuple, b: tuple) -> float:
    return sum((p - q) ** 2 for p, q in zip(a, b)) ** 0.5


def test_placing_a_new_actor() -> None:
    # Select your actor is open on its first kind; the stand-in makes the soldiers asked for.
    start = lab("wait", state="catalog")
    check("Select your actor opens on the first kind", start.get("catalog") is True and start.get("chosen") == 0)
    check("with no actor in the film yet", actors(start) == [])

    asked = lab(f"{SELECT}; {ARRIVE}", state="catalog")
    check("selecting a kind asks for its soldier at once", asked.get("made") == 1)
    check("and closes Select your actor", asked.get("catalog") is False)
    there = actors(asked)
    check("he is an actor of the film as soon as he is there", len(there) == 1)
    check("of the kind selected", len(there) == 1 and there[0].get("kit") == KITS[0])
    check("with the soldier made for him", len(there) == 1 and there[0].get("soldier") != "")
    check("and is still being placed", asked.get("placing") is True)

    at_a = lab(f"{SELECT}; {ARRIVE}; move {GROUND_A}; wait", state="catalog")
    at_b = lab(f"{SELECT}; {ARRIVE}; move {GROUND_A}; wait; move {GROUND_B}; wait", state="catalog")
    a, b = actors(at_a), actors(at_b)
    check("he stands where the pointer is on the ground", len(a) == 1 and a[0].get("marked") is True)
    check("and goes where it goes", len(a) == 1 and len(b) == 1 and apart(feet(a[0]), feet(b[0])) > 0.5)
    check("facing the camera", len(b) == 1 and b[0].get("faced") is True)
    check("being placed all the while", at_b.get("placing") is True)

    put = lab(f"{SELECT}; {ARRIVE}; move {GROUND_A}; wait; move {GROUND_B}; wait; down; up", state="catalog")
    down = actors(put)
    check("a click puts him down where he stands",
          len(down) == 1 and len(b) == 1 and apart(feet(down[0]), feet(b[0])) < 0.001)
    check("and ends the placing", put.get("placing") is False)
    check("as one step", put.get("undo") == "Add actor" and put.get("can_redo") is False)

    undone = lab(f"{SELECT}; {ARRIVE}; move {GROUND_A}; wait; move {GROUND_B}; wait; down; up; run undo", state="catalog")
    check("that one undo takes away whole", actors(undone) == [] and undone.get("undo") == start.get("undo"))

    third = lab(f"right; right up; right; right up; {SELECT}; {ARRIVE}; move {GROUND_A}; wait; down; up", state="catalog")
    kind = actors(third)
    check("the kind chosen with the arrows is the one made", len(kind) == 1 and kind[0].get("kit") == KITS[2])

    quick = lab(f"{SELECT}; move {GROUND_A}; down; up; {ARRIVE}", state="catalog")
    early = actors(quick)
    check("a click before he is there puts him where the click was",
          len(early) == 1 and len(a) == 1 and apart(feet(early[0]), feet(a[0])) < 0.001)
    check("of the kind selected too", len(early) == 1 and early[0].get("kit") == KITS[0])
    check("and ends the placing", quick.get("placing") is False)

    here = lab(f"run add-actor-here:2; {ARRIVE}; wait", state="makes")
    put_here = actors(here)
    check("an actor added in the middle of the picture is of the kind asked for",
          len(put_here) == 1 and put_here[0].get("kit") == KITS[2] and put_here[0].get("marked") is True)
    check("and is not carried by the pointer", here.get("placing") is False)


def test_giving_a_new_actor_up() -> None:
    start = lab("wait", state="catalog")

    gone = lab(f"{SELECT}; {ARRIVE}; move {GROUND_A}; wait; esc; esc up", state="catalog")
    check("Esc while he is carried takes him out of the film", actors(gone) == [])
    check("ends the placing", gone.get("placing") is False)
    check("leaves nothing to redo", gone.get("can_redo") is False)
    check("and nothing more to undo than before", gone.get("undo") == start.get("undo"))
    check("his soldier stays the game's", gone.get("made") == 1)

    before = lab(f"{SELECT}; esc; esc up; {ARRIVE}; wait", state="catalog")
    check("Esc before he is there leaves no actor", actors(before) == [] and before.get("placing") is False)
    check("though his soldier was asked for", before.get("made") == 1)
    check("and nothing of it to undo or redo",
          before.get("undo") == start.get("undo") and before.get("can_redo") is False)

    again = lab(f"{SELECT}; {ARRIVE}; move {GROUND_A}; wait; esc; esc up; run add-actor; wait; {SELECT}; {ARRIVE}; "
                f"move {GROUND_B}; wait; down; up", state="catalog")
    check("the soldier given up is given again to the next actor of his kind",
          again.get("made") == 1 and len(actors(again)) == 1)

    plus = lab(f"{SELECT}; {ARRIVE}; move {GROUND_A}; wait; run add-actor; wait", state="catalog")
    check("+ while he is carried gives him up as Esc does", actors(plus) == [] and plus.get("placing") is False)

    taken = lab(f"{SELECT}; {ARRIVE}; move {GROUND_A}; wait; run undo; wait", state="catalog")
    check("an undo while he is carried ends the placing", actors(taken) == [] and taken.get("placing") is False)

    # An actor carried that Ctrl+Z took away, then more undone, and the next actor carried given up with Esc:
    # what there was to redo when he was picked comes back (2026-12-09 review: the undo's cut of the placing
    # outlived it, and the next actor given up lost the redo).
    redo_camera = lab("run add-camera; wait; run undo; wait", state="catalog")
    cut = lab(f"run add-camera; wait; {SELECT}; {ARRIVE}; move {GROUND_A}; wait; run undo; wait; run undo; wait; "
              f"run add-actor; wait; {SELECT}; {ARRIVE}; move {GROUND_B}; wait; esc; esc up; wait", state="catalog")
    check("the lab has a camera to redo", redo_camera.get("can_redo") is True and redo_camera.get("redo") not in (None, ""))
    check("an actor given up after an undo took the one before away leaves the redo as it was",
          actors(cut) == [] and cut.get("placing") is False and cut.get("can_redo") is True
          and cut.get("redo") == redo_camera.get("redo"))


def test_the_catalogs_eye() -> None:
    start = lab("wait", state="catalog")
    check("the one chosen is not shown in the picture unless asked for",
          start.get("booth") is False and start.get("catalog_preview") is False)

    shown = lab(f"move {CATALOG_EYE}; down; up", state="catalog")
    check("the eye shows him in the picture", shown.get("booth") is True)
    check("and is kept for the next time", shown.get("catalog_preview") is True)
    check("with Select your actor still open", shown.get("catalog") is True)

    hidden = lab(f"move {CATALOG_EYE}; down; up; {ARRIVE}; {ARRIVE}; down; up", state="catalog")
    check("the eye again leaves the picture as it is",
          hidden.get("booth") is False and hidden.get("catalog_preview") is False and hidden.get("catalog") is True)

    kept = lab("wait", state="catalog-preview")
    check("with the eye on, Select your actor opens with him shown",
          kept.get("booth") is True and kept.get("catalog") is True)

    back = lab("esc; esc up", state="catalog-preview")
    check("and the picture is the film's again when it closes",
          back.get("booth") is False and back.get("catalog") is False)


def test_selecting_while_the_game_is_busy() -> None:
    # With the eye on, the stand-in is busy for its first frames, bringing the one chosen into the
    # picture: a kind selected then cannot be asked for at once.
    at_a = lab(f"{SELECT}; {ARRIVE}; move {GROUND_A}; wait", state="catalog")

    waited = lab(f"{SELECT}; {ARRIVE}; {ARRIVE}; wait", state="catalog-preview")
    check("a kind selected while the game is busy is asked for when it is free",
          len(actors(waited)) == 1 and waited.get("placing") is True)
    check("and the one that was shown is the one given", waited.get("made") == 1)

    early = lab(f"{SELECT}; move {GROUND_A}; down; up; {ARRIVE}; {ARRIVE}; wait", state="catalog-preview")
    put, a = actors(early), actors(at_a)
    check("a click before he could be asked for is where he comes to",
          len(put) == 1 and len(a) == 1 and apart(feet(put[0]), feet(a[0])) < 0.001)
    check("and ends the placing", early.get("placing") is False)

    never = lab(f"{SELECT}; esc; esc up; {ARRIVE}; {ARRIVE}; wait", state="catalog-preview")
    check("Esc before he could be asked for leaves no actor", actors(never) == [] and never.get("placing") is False)

    # The game is busy with soldiers of its own for a while (it takes one away that no actor has):
    # + still opens Select your actor, and the kind selected is asked for once the game is free.
    opened = lab("run add-actor; wait", state="makes-busy")
    check("+ opens Select your actor while the game is busy with something of its own", opened.get("catalog") is True)
    later = lab(f"run add-actor; wait; {SELECT}; {ARRIVE}; {ARRIVE}; {ARRIVE}; wait", state="makes-busy")
    check("and the kind selected then is asked for when the game is free",
          len(actors(later)) == 1 and later.get("placing") is True)


def box(result: dict, name: str) -> tuple:
    """A rectangle the lab reported, as (left, top, right, bottom): all zero when it reported none."""
    x, y, w, h = result.get(name) or [0, 0, 0, 0]
    return (x, y, x + w, y + h)


def within(inner: tuple, outer: tuple, slack: float = 0.75) -> bool:
    """Whether a rectangle that has a size lies inside another."""
    return (inner[2] > inner[0] and inner[3] > inner[1] and inner[0] >= outer[0] - slack and inner[1] >= outer[1] - slack
            and inner[2] <= outer[2] + slack and inner[3] <= outer[3] + slack)


def card_in_view(result: dict, column: int, row_from_top: int) -> str:
    """The middle of a card of Select your actor, by its column and its row among those in view."""
    cards, one = box(result, "cards_at"), box(result, "chosen_at")
    wide, high = one[2] - one[0], one[3] - one[1]
    gap = ((cards[2] - cards[0]) - 4 * wide) / 3
    return f"{cards[0] + column * (wide + gap) + wide / 2:.0f},{cards[1] + row_from_top * (high + gap) + high / 2:.0f}"


def rows_in_view(result: dict) -> float:
    cards, one = box(result, "cards_at"), box(result, "chosen_at")
    wide, high = one[2] - one[0], one[3] - one[1]
    if wide <= 0 or high <= 0:
        return 0.0
    gap = ((cards[2] - cards[0]) - 4 * wide) / 3
    return ((cards[3] - cards[1]) + gap) / (high + gap)


def test_the_catalogs_cards() -> None:
    # 22 kinds, four across: six rows. A window with the room shows them all.
    roomy = lab("wait", state="catalog")
    check("with the room for it every row of cards is in view", abs(rows_in_view(roomy) - 6) < 0.05)
    check("above the status line", within(box(roomy, "catalog_at"), (0, 0, 1551, box(roomy, "status_at")[1])))
    last = lab(f"move {card_in_view(roomy, 1, 5)}; down; up", state="catalog")
    check("and a click on the last card chooses the last kind", last.get("chosen") == 21)

    # A small window at a large size of the editor has no room for six rows: the cards scroll.
    small = {"size": "960x540", "scale": "1.0"}
    tight = lab("wait", state="catalog", **small)
    whole, cards = box(tight, "catalog_at"), box(tight, "cards_at")
    status = box(tight, "status_at")
    check("in a small window Select your actor stays above the status line",
          within(whole, (0, 0, 960, status[1])))
    check("its cards inside it", within(cards, whole))
    rows = rows_in_view(tight)
    check("in whole rows, fewer than there are", abs(rows - round(rows)) < 0.05 and 2 <= round(rows) < 6)
    check("the one chosen among them", within(box(tight, "chosen_at"), cards))

    down, up = "arrow-down; arrow-down up", "arrow-up; arrow-up up"
    low = lab("; ".join([down] * 5), state="catalog", **small)
    check("the arrows reach the last row", low.get("chosen") == 20)
    check("which comes into view", within(box(low, "chosen_at"), box(low, "cards_at")))
    high = lab("; ".join([down] * 5 + [up] * 5), state="catalog", **small)
    check("and the first row again", high.get("chosen") == 0 and within(box(high, "chosen_at"), box(high, "cards_at")))

    middle = f"{(cards[0] + cards[2]) / 2:.0f},{(cards[1] + cards[3]) / 2:.0f}"
    lowest = card_in_view(tight, 0, max(0, round(rows) - 1))
    wheeled = lab(f"move {middle}; wheel -20; wait; move {lowest}; down; up", state="catalog", **small)
    check("the wheel brings the last row into view, where a click chooses in it", wheeled.get("chosen") == 20)

    select = f"{whole[2] - 60:.0f},{whole[3] - 28:.0f}"
    picked = lab(f"move {select}; down; up; wait", state="catalog", **small)
    check("Select is under the cards and clear of them", picked.get("catalog") is False and picked.get("made") == 1)
    eye = f"{cards[2] - 11:.0f},{cards[3] + 17:.0f}"
    shown = lab(f"move {eye}; down; up", state="catalog", **small)
    check("and so is the eye", shown.get("booth") is True and shown.get("catalog") is True)

    # Open with room for every row, then the editor is made larger (the window's size or the size
    # in Settings changed): it takes the size it would have opened at.
    grown = lab("scale 1.0; wait; wait", state="catalog", size="960x540", scale="0.7")
    check("it keeps to the room when the editor's size changes while it is open",
          within(box(grown, "catalog_at"), (0, 0, 960, box(grown, "status_at")[1])))
    check("where it would have opened, and as big",
          all(abs(a - b) < 1.5 for a, b in zip(whole, box(grown, "catalog_at")))
          and abs(rows_in_view(grown) - rows) < 0.05)


def test_removing_the_levels_soldiers() -> None:
    # A game that cannot take the level's soldiers away has no button for it.
    without = lab("wait; wait", state="world")
    check("no button where the game cannot take them away", box(without, "clear_at")[2] == 0)

    # "world-level": the stand-in can, and its level has twelve soldiers.
    shown = lab("wait; wait", state="world-level")
    button = box(shown, "clear_at")
    check("the World page ends with the button",
          within(button, (1272, 60, 1551, box(shown, "status_at")[1])) and button[2] - button[0] > 150)
    check("the level has its soldiers and nothing was asked", shown.get("level_soldiers") == 12 and shown.get("clears") == 0)
    on = f"{(button[0] + button[2]) / 2:.0f},{(button[1] + button[3]) / 2:.0f}"

    once = lab(f"move {on}; down; up; wait; wait", state="world-level")
    check("one click takes nobody away: it asks first", once.get("clears") == 0 and once.get("level_soldiers") == 12)

    away = lab(f"move {on}; down; up; wait; move {GROUND_A}; wait; move {on}; wait; down; up; wait; wait",
               state="world-level")
    check("the pointer leaving lets go, and the next click asks again", away.get("clears") == 0)

    twice = lab(f"move {on}; down; up; wait; down; up; {ARRIVE}; wait; wait", state="world-level")
    check("a second click takes them away", twice.get("clears") == 1 and twice.get("level_soldiers") == 0)
    check("and the editor says how many went", "12 soldiers" in twice.get("said", ""))
    # It is the Calm stage: the second click switches it on.
    check("the stage is calm after the second click", twice.get("calm") is True and once.get("calm") is False)
    stopped = lab(f"move {on}; down; up; wait; down; up; {ARRIVE}; wait; wait; down; up; wait; wait", state="world-level")
    check("one click on a calm stage stops it, and asks nothing", stopped.get("calm") is False and stopped.get("clears") == 1
          and "Calm stage is off" in stopped.get("said", ""))

    # Some stay (the stand-in's "world-level-stay": three have no spawner): the editor says so.
    some = lab(f"move {on}; down; up; wait; down; up; {ARRIVE}; wait; wait", state="world-level-stay")
    check("soldiers that stay are told of", some.get("level_soldiers") == 3 and "3 soldiers stay" in some.get("said", ""))

    # The game is at work on something else ("world-level-refused"): nothing is asked, and it is said.
    refused = lab(f"move {on}; down; up; wait; down; up; {ARRIVE}; wait; wait", state="world-level-refused")
    check("a request the game cannot take is told of, and nobody goes",
          refused.get("level_soldiers") == 12 and "try again" in refused.get("said", ""))
    check("and the stage is not calm", refused.get("calm") is False)

    # Calm switched on without the button (a command, "world-level-calm"): its first clear is the
    # level's soldiers, not ones the mission brought (seen live 2026-12-08: "28 soldiers the mission
    # brought were taken away" right after `stage calm on`).
    commanded = lab(f"{ARRIVE}; wait; wait", state="world-level-calm")
    check("calm by command: the first clear is told of as the level's",
          commanded.get("calm") is True and "12 soldiers of the level were taken away" in commanded.get("said", "")
          and "mission brought" not in commanded.get("said", ""))


# The animation browser of "browser-actor": open on 3P/Traversal with A_3P_Vault_High_01 chosen, and
# Actor 1's row of the timeline under the cameras'. The rows of the clips, its two buttons, his row.
VAULT_HIGH = "520,253"
VAULT_LOW = "520,285"
CLIP_ADD = "609,447"
CLIP_PLAY = "640,447"
ACTOR_LANE_Y = 719


def his_clips(result: dict) -> list:
    return [clip for actor in actors(result) for clip in actor.get("clips", [])]


def test_the_animation_browser() -> None:
    opened = lab("wait", state="browser-actor")
    check("the browser opens with no clip on his row", opened and his_clips(opened) == [])

    # Dragged out of the list and let go on his row at frame 120: it is his from there, as long as the
    # clip plays (2.07 s, 124 frames at the film's 60).
    to = f"{LANE_X + LANE_FRAME * 120:.1f},{ACTOR_LANE_Y}"
    dropped = lab(f"move {VAULT_HIGH}; down; move 530,258; move 560,320; move 500,600; move {to}; wait; up; wait; wait",
                  state="browser-actor")
    clips = his_clips(dropped)
    check("a clip dragged onto his row is his", len(clips) == 1 and clips[0]["label"].endswith("/A_3P_Vault_High_01"))
    check("where it was let go, as long as it plays",
          len(clips) == 1 and near(clips[0]["start"], 120) and near(clips[0]["length"], 124))

    # Another chosen, then + : at the playhead (240).
    added = lab(f"move {VAULT_LOW}; down; up; wait; move {CLIP_ADD}; down; up; wait; wait", state="browser-actor")
    clips = his_clips(added)
    check("+ puts the chosen clip on his row at the playhead",
          len(clips) == 1 and clips[0]["label"].endswith("/A_3P_Vault_Low_01") and clips[0]["start"] == 240)

    # Play: the actor's soldier plays the chosen clip now, and nothing goes on the timeline.
    played = lab(f"move {CLIP_PLAY}; down; up; wait; wait", state="browser-actor")
    check("Play plays the chosen clip on him", played.get("played", "").endswith("/A_3P_Vault_High_01") and his_clips(played) == [])


def middle_of(rect: tuple) -> str:
    return f"{(rect[0] + rect[2]) / 2:.0f},{(rect[1] + rect[3]) / 2:.0f}"


def along(rect: tuple, t: float) -> str:
    """A point of a slider's well, `t` of the way along it."""
    return f"{rect[0] + (rect[2] - rect[0]) * t:.0f},{(rect[1] + rect[3]) / 2:.0f}"


def first_clip(result: dict) -> dict:
    clips = his_clips(result)
    return clips[0] if clips else {}


def test_a_performances_timing() -> None:
    # "performance-timing": Actor 1's first performance (Front_01: its cue plays 1.5 s; 96 frames on the
    # timeline from 90, the next at 260) is picked, and the Actor page shows how it is performed.
    start = lab("wait", state="performance-timing")
    clip = first_clip(start)
    check("the picked performance plays as the game plays it",
          clip.get("speed") == 1 and clip.get("reverse") is False and clip.get("in") == 0 and clip.get("hold") is False)
    speed, reverse, begins, hold = (box(start, name) for name in ("clip_speed_at", "clip_reverse_at", "clip_in_at", "clip_hold_at"))
    check("its speed, direction, start and freeze frame are on the page, in that order",
          all(r[2] > r[0] for r in (speed, reverse, begins, hold)) and speed[1] < reverse[1] < begins[1] < hold[1])
    check("its rows are on the Actor page", all(r[0] > 1270 for r in (speed, reverse, begins, hold)))

    flipped = lab(f"move {middle_of(reverse)}; down; up; wait; wait", state="performance-timing")
    check("Reverse plays it backward, one undo step", first_clip(flipped).get("reverse") is True
          and flipped.get("undo") == "Reverse performance")

    # Speed: a drag to the slider's left end is the slowest; the whole drag is one undo step.
    left = f"{speed[0] - 30:.0f},{(speed[1] + speed[3]) / 2:.0f}"
    slowest = lab(f"move {along(speed, 0.6)}; down; move {along(speed, 0.3)}; move {left}; wait; up; wait",
                  state="performance-timing")
    check("dragged to the left end it plays at a tenth", first_clip(slowest).get("speed") == 0.1
          and slowest.get("undo") == "Change performance's speed")
    undone = lab(f"move {along(speed, 0.6)}; down; move {along(speed, 0.3)}; move {left}; wait; up; wait; run undo; wait",
                 state="performance-timing")
    check("one undo takes the whole drag back", first_clip(undone).get("speed") == 1)
    # Half speed sits where log2 puts it between a tenth and four times; the slider takes it to 0.5.
    half = (math.log2(0.5) - math.log2(0.1)) / (math.log2(4) - math.log2(0.1))
    halved = lab(f"move {along(speed, 0.6)}; down; move {along(speed, half)}; wait; up; wait", state="performance-timing")
    check("near half speed is half speed", first_clip(halved).get("speed") == 0.5)
    # Fit length: as long as the cue takes once at half speed (180 frames), but no further than the
    # next performance (at 260): 170.
    fitted = lab(f"move {along(speed, 0.6)}; down; move {along(speed, half)}; wait; up; wait; "
                 f"move {middle_of(box(start, 'clip_fit_at'))}; down; up; wait; wait", state="performance-timing")
    check("Fit length makes it as long as its cue at its speed, up to the next one",
          first_clip(fitted).get("length") == 170 and fitted.get("undo") == "Fit performance's length")

    # Starts at: halfway along is halfway through the cue (45 of its 90 60ths).
    later = lab(f"move {along(begins, 0.2)}; down; move {along(begins, 0.5)}; wait; up; wait", state="performance-timing")
    check("Starts at halfway along is halfway into the cue", near(first_clip(later).get("in"), 45, 2))

    frozen = lab(f"move {middle_of(hold)}; down; up; wait; wait", state="performance-timing")
    check("Freeze frame holds it", first_clip(frozen).get("hold") is True and frozen.get("undo") == "Freeze performance")
    check("and the rows stay where they were", box(frozen, "clip_hold_at") == hold)


def test_removing_an_actor_by_its_action() -> None:
    # "Remove this actor", as "Remove this camera": the actor the Actor page shows, by search actions or command
    # (an actor carried across a swap has no undo step that takes him away).
    # "actor-mark": Actor 1 on the Actor page, Actor 2 beside him.
    start = lab("wait", state="actor-mark")
    check("the film has two actors", [a.get("name") for a in actors(start)] == ["Actor 1", "Actor 2"])
    gone = lab("run remove-actor; wait", state="actor-mark")
    check("Remove this actor takes the one the Actor page shows out of the film, one undo step",
          [a.get("name") for a in actors(gone)] == ["Actor 2"] and gone.get("undo") == "Remove Actor 1")
    back = lab("run remove-actor; wait; run undo; wait", state="actor-mark")
    check("and one undo brings him back", [a.get("name") for a in actors(back)] == ["Actor 1", "Actor 2"])
    both = lab("run remove-actor; wait; run remove-actor; wait", state="actor-mark")
    check("again, the page shows the next and that one goes", actors(both) == [] and both.get("undo") == "Remove Actor 2")
    empty = lab("run remove-actor; wait; run remove-actor; wait; run remove-actor; wait", state="actor-mark")
    check("with no actor left it removes nothing more", actors(empty) == [] and empty.get("undo") == "Remove Actor 2")


def in_picture(result: dict, u: float, v: float) -> str:
    """A point of the picture, by how far across and down it is (0 to 1)."""
    left, top, right, bottom = box(result, "monitor_at")
    return f"{left + (right - left) * u:.0f},{top + (bottom - top) * v:.0f}"


def walks(result: dict) -> list:
    """The first actor's walks: start, gait, points and frames of each."""
    found = actors(result)
    return (found[0].get("walks") or []) if found else []


def test_gait_keys() -> None:
    # "actor-walk": Actor 1 with a walk from frame 110, the playhead at 200 (90 frames into it). The
    # diamond before Gait keys the gait there; with keys, a gait chosen at the playhead is keyed
    # there; without, it is the walk's own. Tall: the walk section sits below the fold of the usual
    # window.
    def tall(script: str) -> dict:
        return lab(script, state="actor-walk", size="1551x1300")

    start = tall("wait")
    check("the lab has the walk with no gait keys", len(walks(start)) == 1 and walks(start)[0].get("gait_keys") == [])
    diamond, well = named(start, "walk:gait-key"), named(start, "walk:gait-well")
    check("the Gait row has its diamond, left of its choices", diamond[2] > diamond[0] and diamond[2] <= well[0] + 90)
    x0, x1, y = well[0], well[2], (well[1] + well[3]) / 2

    def at(share: float) -> str:
        return f"{x0 + (x1 - x0) * share:.0f},{y:.0f}"

    plain = tall(f"move {at(0.43)}; down; up; wait")
    check("a gait chosen with no keys is the walk's own", walks(plain)[0].get("gait") == "run" and walks(plain)[0].get("gait_keys") == [])
    keyed = tall(f"move {middle_of(diamond)}; down; up; wait")
    check("the diamond keys the gait at the playhead, 90 frames in",
          walks(keyed)[0].get("gait_keys") == [{"at": 90, "gait": "walk"}] and walks(keyed)[0].get("gait") == "walk")
    crouched = tall(f"move {middle_of(diamond)}; down; up; wait; move {at(0.85)}; down; up; wait")
    check("with a key, a gait chosen is keyed there and the walk's own stays",
          walks(crouched)[0].get("gait_keys") == [{"at": 90, "gait": "crouch"}] and walks(crouched)[0].get("gait") == "walk")
    gone = tall(f"move {middle_of(diamond)}; down; up; wait; move {middle_of(diamond)}; down; up; wait")
    check("the diamond again takes the key away", walks(gone)[0].get("gait_keys") == [])
    undone = tall(f"move {middle_of(diamond)}; down; up; wait; run undo; wait")
    check("and a key is one step of undo", walks(undone)[0].get("gait_keys") == [])
    longer = tall(f"move {middle_of(diamond)}; down; up; wait; move {at(0.85)}; down; up; wait")
    check("a walk that crouches from its middle takes longer", walks(longer)[0].get("frames", 0) > walks(start)[0].get("frames", 0))
    bar_key = named(longer, "walk-gait-key:" + str(actors(longer)[0].get("id")) + ":0:0")
    check("and shows its key as a diamond on its bar", bar_key[2] > bar_key[0])


def test_track_visibility() -> None:
    for state, get_item in (("vehicle-cue", tank_of), ("actor-walk-death", lambda r: actors(r)[0])):
        start = lab("wait", state=state)
        item = get_item(start)
        eye = named(start, f"track-visible:{item['id']}")
        check(f"{state} has a visibility button", eye[2] > eye[0])
        click = f"move {middle_of(eye)}; down; up; wait; wait"
        hidden = lab(click, state=state)
        check(f"{state} hides without seeking or changing keys",
              get_item(hidden) == dict(item, hidden=True) and hidden["playhead"] == start["playhead"])
        if state == "actor-walk-death":
            check("the eye leaves the actor disclosure closed", named(hidden, f"death-row:{item['id']}")[2] == 0)
        check(f"{state} can be shown again", get_item(lab(f"{click}; {click}", state=state)) == item)
        check(f"{state} visibility is undoable", get_item(lab(f"{click}; run undo; wait", state=state)) == item)


def test_shared_actor_dropdown() -> None:
    state = "actor-walk-death"
    start = lab("wait", state=state)
    actor = actors(start)[0]["id"]
    arrow = named(start, f"track-open:{actor}")
    clip = f"death-clip:{actor}:0"
    gait = f"gait-key:{actor}:0:0"
    track = named(start, f"track:{actor}")
    folded = named(start, clip)
    check("one actor arrow controls gait and death rows",
          arrow[2] > arrow[0] and named(start, f"effect-open:{actor}")[2] == 0)
    check("the collapsed actor shows the death clip on the parent track",
          track[1] <= folded[1] < folded[3] <= track[3] and folded[2] > folded[0])
    toggle = f"move {middle_of(arrow)}; down; up; wait; wait"
    opened = lab(toggle, state=state)
    death_row = named(opened, f"death-row:{actor}")
    expanded = named(opened, clip)
    check("the arrow opens both rows and keeps the death timing",
          named(opened, gait)[2] > 0 and death_row[1] <= expanded[1] < expanded[3] <= death_row[3]
          and expanded[::2] == folded[::2])
    closed = lab(f"{toggle}; {toggle}", state=state)
    check("closing both rows returns the clip to the parent",
          named(closed, gait)[2] == named(closed, f"death-row:{actor}")[2] == 0 and named(closed, clip) == folded)
    deleted = lab(f"move {middle_of(folded)}; down; up; wait; key delete; key delete up; wait", state=state)
    check("a folded death clip can be picked independently of the walk",
          not actors(deleted)[0]["clips"] and len(walks(deleted)) == 1)


def test_gait_keys_on_the_timeline() -> None:
    # "actor-walk-keys": Actor 1's walk from frame 110 with a run keyed 90 frames in. The arrow on
    # his track's name opens a row of gait keys under it: a key there is dragged along the walk,
    # given another gait by a right click, taken away by Delete.
    start = lab("wait", state="actor-walk-keys")
    actor = actors(start)[0]
    point = f"walk-point:{actor.get('id')}:0:0"
    check("an unselected actor's path is hidden", named(start, point)[2] == 0)
    track = named(start, f"track:{actor.get('id')}")
    selected = lab(f"move {track[0] + 8:.0f},{(track[1] + track[3]) / 2:.0f}; down; up; wait", state="actor-walk-keys")
    check("selecting the actor reveals the path", named(selected, point)[2] > 0)
    arrow = named(start, "track-open:" + str(actor.get("id")))
    check("his track's name has the arrow", arrow[2] > arrow[0])
    key_box = "gait-key:" + str(actor.get("id")) + ":0:0"
    check("the row is shut to begin with", named(start, key_box)[2] == 0)
    opened = lab(f"move {middle_of(arrow)}; down; up; wait", state="actor-walk-keys")
    key = named(opened, key_box)
    check("the arrow opens it, with the key on it", key[2] > key[0])
    bar_box = "walk-gait-key:" + str(actor.get("id")) + ":0:0"
    closed_marker, open_marker = named(start, bar_box), named(opened, bar_box)
    check("the duplicated marker is smaller with the gait row open",
          0 < open_marker[2] - open_marker[0] < closed_marker[2] - closed_marker[0])
    shut = lab(f"move {middle_of(arrow)}; down; up; wait; move {middle_of(arrow)}; down; up; wait", state="actor-walk-keys")
    check("and shuts it again", named(shut, key_box)[2] == 0)
    open_ = f"move {middle_of(arrow)}; down; up; wait"
    kx, ky = (key[0] + key[2]) / 2, (key[1] + key[3]) / 2
    picked = lab(f"{open_}; move {kx + 3:.0f},{ky:.0f}; down; up; wait", state="actor-walk-keys")
    check("clicking on a gait key takes the playhead to its exact frame",
          picked.get("playhead") == walks(start)[0]["start"] + 90)
    dragged = lab(f"{open_}; move {kx:.0f},{ky:.0f}; down; move {kx + 20:.0f},{ky:.0f}; move {kx + 40:.0f},{ky:.0f}; up; wait",
                  state="actor-walk-keys")
    moved = walks(dragged)[0].get("gait_keys") or [{}]
    check("dragged, it moves along the walk", moved[0].get("at", 0) > 90 and moved[0].get("gait") == "run")
    check("dragging a gait key leaves the playhead where it is", dragged.get("playhead") == start.get("playhead"))
    undone = lab(f"{open_}; move {kx:.0f},{ky:.0f}; down; move {kx + 40:.0f},{ky:.0f}; up; wait; run undo; wait", state="actor-walk-keys")
    check("one undo puts it back", walks(undone)[0].get("gait_keys") == [{"at": 90, "gait": "run"}])
    deleted = lab(f"{open_}; move {kx:.0f},{ky:.0f}; down; up; wait; key delete; key delete up; wait", state="actor-walk-keys")
    check("Delete takes the picked key away", walks(deleted)[0].get("gait_keys") == [])


def test_the_walk_tool() -> None:
    # "actor-mark": Actor 1 stands on a mark a few metres in front of the camera; the Actor page shows him.
    start = lab("wait", state="actor-mark")
    check("the actor has no walk to begin with", walks(start) == [])
    check("the lab says where the picture is", box(start, "monitor_at")[2] > 0)
    a, b, c = in_picture(start, 0.55, 0.80), in_picture(start, 0.72, 0.76), in_picture(start, 0.85, 0.88)
    draw_two = f"run draw-walk; wait; move {a}; down; up; wait; move {b}; down; up; wait"

    plain = lab(f"move {a}; down; up; wait", state="actor-mark")
    check("without the walk tool a click on the ground makes no walk", walks(plain) == [])

    two = lab(draw_two, state="actor-mark")
    drawn = walks(two)
    check("each click on the ground with the walk tool adds a point to one walk",
          len(drawn) == 1 and drawn[0].get("points") == 2 and drawn[0].get("gait") == "walk")
    check("the walk sets off at the playhead", bool(drawn) and drawn[0].get("start") == start.get("playhead"))
    check("and lasts as long as its path takes", bool(drawn) and drawn[0].get("frames", 0) > 1)
    check("the walk is one undo step", two.get("undo") == "Draw walk")
    check("the actor keeps his mark", feet(actors(two)[0]) == feet(actors(start)[0]) if actors(two) else False)

    three = lab(f"{draw_two}; move {c}; down; up; wait", state="actor-mark")
    check("a longer path makes a longer walk",
          bool(drawn) and len(walks(three)) == 1 and walks(three)[0].get("frames", 0) > drawn[0].get("frames", 0))

    run = lab(f"run draw-walk; wait; run toggle-walk-gait; wait; move {a}; down; up; wait; move {b}; down; up; wait",
              state="actor-mark")
    ran = walks(run)
    check("Run makes the walk a run", len(ran) == 1 and ran[0].get("gait") == "run")
    check("a run of the same path is shorter on the timeline",
          bool(drawn) and len(ran) == 1 and 1 <= ran[0].get("frames", 0) < drawn[0].get("frames", 0))
    switched = lab(f"{draw_two}; run toggle-walk-gait; wait", state="actor-mark")
    check("choosing Run while drawing changes the walk drawn",
          len(walks(switched)) == 1 and walks(switched)[0].get("gait") == "run")
    # Crouch: the gait after Run.
    crouched = walks(lab(f"{draw_two}; run toggle-walk-gait; wait; run toggle-walk-gait; wait", state="actor-mark"))
    check("a second turn of the gait crouches him",
          len(crouched) == 1 and crouched[0].get("gait") == "crouch")
    check("a crouched walk lasts as long as its path takes",
          bool(drawn) and len(crouched) == 1 and crouched[0].get("frames", 0) >= drawn[0].get("frames", 0))

    ended = lab(f"run draw-walk; wait; move {a}; down; up; wait; esc; esc up; wait; move {b}; down; up; wait",
                state="actor-mark")
    check("Esc ends the tool, the walk drawn stays, and a click after it adds nothing",
          len(walks(ended)) == 1 and walks(ended)[0].get("points") == 1)
    right = lab(f"run draw-walk; wait; move {a}; down; up; wait; rdown; rup; wait; move {b}; down; up; wait",
                state="actor-mark")
    check("a right click ends it too", len(walks(right)) == 1 and walks(right)[0].get("points") == 1)
    entered = lab(f"run draw-walk; wait; move {a}; down; up; wait; enter; enter up; wait; move {b}; down; up; wait",
                  state="actor-mark")
    check("and Enter", len(walks(entered)) == 1 and walks(entered)[0].get("points") == 1)
    again = lab(f"{draw_two}; esc; esc up; wait; run draw-walk; wait; move {c}; down; up; wait", state="actor-mark")
    check("the tool again draws a second walk, after the first",
          len(walks(again)) == 2 and walks(again)[1].get("start", 0) >= walks(again)[0].get("start", 0) + walks(again)[0].get("frames", 0))

    undone = lab(f"{draw_two}; esc; esc up; wait; run undo; wait", state="actor-mark")
    check("one undo takes the whole walk drawn away", walks(undone) == [])
    # The user's Ctrl+Z of 2026-12-08 while the tool was still drawing: the tool kept the walk's place
    # in his list, read past its end and the game hung.
    mid = lab(f"{draw_two}; run undo; wait; wait", state="actor-mark")
    check("undo while drawing takes the walk away and the editor goes on", bool(mid) and walks(mid) == [])
    fresh = lab(f"{draw_two}; run undo; wait; move {c}; down; up; wait", state="actor-mark")
    check("and the tool's next click starts a new walk", len(walks(fresh)) == 1 and walks(fresh)[0].get("points") == 1)
    redone = lab(f"{draw_two}; run undo; wait; run redo; wait; move {c}; down; up; wait", state="actor-mark")
    check("redo brings the walk back; the next click starts another after it",
          len(walks(redone)) == 2 and walks(redone)[0].get("points") == 2 and walks(redone)[1].get("points") == 1)
    clear = in_picture(start, 0.40, 0.86)   # ground with no walk point on it
    second = lab(f"{draw_two}; esc; esc up; wait; run draw-walk; wait; move {c}; down; up; wait; run undo; wait; "
                 f"move {clear}; down; up; wait", state="actor-mark")
    check("undo of a second walk while drawing it leaves the first as it was",
          len(walks(second)) == 2 and walks(second)[0].get("points") == 2 and walks(second)[1].get("points") == 1)
    # A walk drawn from the start goes before the first one: undone, its place in his list is the other walk's.
    before = lab(f"{draw_two}; esc; esc up; wait; run to-start; wait; run draw-walk; wait; move {clear}; down; up; "
                 f"wait; run undo; wait; move {c}; down; up; wait", state="actor-mark")
    check("undo of a walk drawn before another leaves that other one as it was",
          sorted(w.get("points") for w in walks(before)) == [1, 2])
    deleted = lab(f"{draw_two}; run unkey; wait", state="actor-mark")
    check("Delete while drawing takes the last point back", len(walks(deleted)) == 1 and walks(deleted)[0].get("points") == 1)
    gone = lab(f"{draw_two}; run unkey; wait; run unkey; wait", state="actor-mark")
    check("and again the point before; the last one takes the walk", walks(gone) == [])

    dragged = lab(f"{draw_two}; esc; esc up; wait; move {b}; down; wait; move {c}; wait; up; wait", state="actor-mark")
    check("a point of the picked actor's walk is dragged along the ground",
          len(walks(dragged)) == 1 and walks(dragged)[0].get("points") == 2 and bool(drawn) and
          walks(dragged)[0].get("frames") != drawn[0].get("frames"))
    check("in one undo step", dragged.get("undo") == "Move walk point")

    # Extend adds new points onto the end of a finished walk (tall window so the Walk list is visible).
    tall_start = lab("wait", state="actor-mark", size="1551x1300")
    ta, tb, tc = in_picture(tall_start, 0.55, 0.80), in_picture(tall_start, 0.72, 0.76), in_picture(tall_start, 0.85, 0.88)
    tall_draw_two = f"run draw-walk; wait; move {ta}; down; up; wait; move {tb}; down; up; wait"
    finished_walk = lab(f"{tall_draw_two}; esc; esc up; wait", state="actor-mark", size="1551x1300")
    ext_walk_btn = named(finished_walk, "walk:extend:0")
    check("a walk row has an Extend button", ext_walk_btn[2] > ext_walk_btn[0])
    extended_walk = lab(f"{tall_draw_two}; esc; esc up; wait; move {middle_of(ext_walk_btn)}; down; up; wait; "
                        f"move {tc}; down; up; wait; esc; esc up; wait", state="actor-mark", size="1551x1300")
    check("Extend appends new points to the same walk",
          len(walks(extended_walk)) == 1 and walks(extended_walk)[0].get("points") == 3)

    # From the end of the film the walk makes the film longer: the timeline grows with the path.
    late = lab(f"run to-end; wait; {draw_two}", state="actor-mark")
    late_walks = walks(late)
    check("a walk past the end of the film makes the film long enough for it",
          len(late_walks) == 1 and late.get("length") == late_walks[0].get("start", 0) + late_walks[0].get("frames", 0) and
          late.get("length", 0) > start.get("length", 0))


def test_recording_an_actors_take() -> None:
    # "Record a take" beside "Draw a walk": the person walks in first person and their moves become the actor's,
    # from the playhead. The lab's host ends every take as a 3 m walk straight on, two seconds long.
    start = lab("wait", state="actor-mark")
    button = box(start, "record_take_at")
    check("the Actor page has Record a take", button[2] > button[0] and button[3] > button[1])
    check("nothing is recorded to begin with", start.get("took_for") == 0 and walks(start) == [])
    him = actors(start)[0] if actors(start) else {}

    # With the Weapon row (2026-12-14) the page is longer than its panel at this size, and the Walk
    # section's buttons stand at its lower edge: the wheel brings them up, as a person would.
    reach = f"move {middle_of(named(start, 'weapon'))}; wheel -6; wait; wait"
    button = box(lab(reach, state="actor-mark"), "record_take_at")
    clicked = lab(f"{reach}; move {middle_of(button)}; down; up; wait", state="actor-mark")
    check("a click records a take for the actor the page shows", clicked.get("took_for") == him.get("id")
          and clicked.get("recorded") is False)
    took = walks(clicked)
    check("his take lands on his track as one walk named Take 1",
          len(took) == 1 and took[0].get("take") == "Take 1" and took[0].get("points") == 0)
    check("from the playhead", bool(took) and took[0].get("start") == start.get("playhead"))
    check("as long as it was recorded (two seconds of the lab's 60 fps film)", bool(took) and took[0].get("frames") == 120)
    check("he keeps his mark", feet(actors(clicked)[0]) == feet(him) if actors(clicked) else False)
    check("in one undo step", clicked.get("undo") == "Record a take")

    by_name = lab("run record-take; wait", state="actor-mark")
    check("search actions records one too", len(walks(by_name)) == 1 and walks(by_name)[0].get("take") == "Take 1")
    second = lab("run record-take; wait; run record-take; wait", state="actor-mark")
    check("a second take follows the first and is named Take 2",
          [w.get("take") for w in walks(second)] == ["Take 1", "Take 2"] and
          walks(second)[1].get("start", 0) >= walks(second)[0].get("start", 0) + walks(second)[0].get("frames", 0))
    undone = lab("run record-take; wait; run undo; wait", state="actor-mark")
    check("one undo takes the take away", walks(undone) == [])


def test_folding_perform() -> None:
    start = lab("wait", state="actor-mark")
    title = box(start, "perform_at")
    cues = box(start, "cues_at")
    check("Perform is open at first, its cues listed",
          start.get("perform_open") is True and title[2] > title[0] and cues[3] > cues[1])
    folded = lab(f"move {middle_of(title)}; down; up; wait; wait", state="actor-mark")
    after = box(folded, "record_take_at")
    check("a click on its title folds it away: no list of cues",
          folded.get("perform_open") is False and box(folded, "cues_at") == (0, 0, 0, 0))
    check("and what comes after it moves up", after[1] < box(start, "record_take_at")[1] - 50)
    unfolded = lab(f"move {middle_of(title)}; down; up; wait; move {middle_of(title)}; down; up; wait; wait",
                   state="actor-mark")
    check("another click brings it back", unfolded.get("perform_open") is True and box(unfolded, "cues_at")[3] > 0)


def vehicles(result: dict) -> list:
    return result.get("vehicles") or []


def vehicle(result: dict, name: str) -> dict:
    for one in vehicles(result):
        if one.get("name") == name:
            return one
    return {}


def where(one: dict) -> tuple:
    return (one.get("x", 0.0), one.get("y", 0.0), one.get("z", 0.0))


def on_screen(one: dict, dx: float = 0.0, dy: float = 0.0) -> str:
    """The middle of a vehicle's ground in the picture, `dx` and `dy` pixels off it."""
    x, y = one.get("at") or [-1, -1]
    return f"{x + dx:.0f},{y + dy:.0f}"


def row_of(one: dict) -> str:
    x, y, w, h = one.get("row") or [0, 0, 0, 0]
    return f"{x + w / 2:.0f},{y + h / 2:.0f}"


def same_place(a: dict, b: dict) -> bool:
    return bool(a) and bool(b) and apart(where(a), where(b)) < 0.001


def test_vehicles_and_walks() -> None:
    # "vehicle-walk": Actor 1 on his mark, an M1 Abrams ahead to his right (2026-12-09 review: a click on a
    # vehicle's ground was taken by the vehicle while the walk tool was on, and from a walk point on it).
    start = lab("wait", state="vehicle-walk")
    tank = vehicle(start, "M1 Abrams")
    check("the lab shows the tank in the picture", (tank.get("at") or [-1])[0] > box(start, "monitor_at")[0])
    on_tank = on_screen(tank)
    clear = in_picture(start, 0.40, 0.86)   # ground with nothing on it, before him
    beside = in_picture(start, 0.55, 0.80)
    drawn = lab(f"run draw-walk; wait; move {on_tank}; down; up; wait; move {clear}; down; up; wait", state="vehicle-walk")
    check("with the walk tool a click on a vehicle's ground adds a point to the walk",
          len(walks(drawn)) == 1 and walks(drawn)[0].get("points") == 2)
    check("and leaves the vehicle where it stands", same_place(vehicle(drawn, "M1 Abrams"), tank))

    dragged = lab(f"run draw-walk; wait; move {on_tank}; down; up; wait; move {clear}; down; up; wait; esc; esc up; wait; "
                  f"move {on_tank}; down; wait; move {beside}; wait; up; wait", state="vehicle-walk")
    check("a walk point on a vehicle's ground is dragged, not the vehicle",
          same_place(vehicle(dragged, "M1 Abrams"), tank) and dragged.get("undo") == "Move walk point")

    # Delete goes to what the last click took (2026-12-09 review: a walk point picked before a vehicle was
    # taken was removed, and the vehicle stayed).
    removed = lab(f"run draw-walk; wait; move {clear}; down; up; wait; move {beside}; down; up; wait; esc; esc up; wait; "
                  f"move {clear}; down; up; wait; move {on_tank}; down; up; wait; run unkey; wait", state="vehicle-walk")
    check("Delete after a click on a vehicle removes the vehicle",
          vehicles(removed) == [] and "Removed M1 Abrams" in removed.get("said", ""))
    check("and not the walk point picked before it", len(walks(removed)) == 1 and walks(removed)[0].get("points") == 2)


def test_turning_a_vehicle() -> None:
    # "vehicles-apart": an M1 Abrams (heading 300) and a UH-60 (heading 30) farther off, the Vehicle page on the tank.
    start = lab("wait", state="vehicles-apart")
    tank, heli = vehicle(start, "M1 Abrams"), vehicle(start, "UH-60 Black Hawk")
    check("the lab shows both vehicles", tank.get("heading") == 300 and heli.get("heading") == 30)
    take_tank = f"move {on_screen(tank)}; down; up; wait"
    follow = f"{take_tank}; run rotate-actors; wait; move {on_screen(tank, 60)}; wait"

    turned = lab(follow, state="vehicles-apart")
    check("R turns the vehicle taken last with the mouse",
          turned.get("vehicle_following") is True and vehicle(turned, "M1 Abrams").get("heading") != 300)

    # Esc gives the turn up whole, with nothing to redo (2026-12-09 review: Esc ran Undo, leaving the turn
    # to redo and undoing only the last part of a turn split by another edit).
    given_up = lab(f"{follow}; esc; esc up; wait", state="vehicles-apart")
    check("Esc gives the turn up: it faces as before",
          given_up.get("vehicle_following") is False and vehicle(given_up, "M1 Abrams").get("heading") == 300)
    check("with nothing of it to undo or redo",
          given_up.get("can_redo") is False and given_up.get("undo") == start.get("undo"))
    split = lab(f"{follow}; run add-camera; wait; move {on_screen(tank, 120)}; wait; esc; esc up; wait", state="vehicles-apart")
    check("a turn split by another edit is given up whole",
          vehicle(split, "M1 Abrams").get("heading") == 300 and split.get("can_redo") is False)
    # With something to redo first, Esc gives it back (2026-12-09 review: the turn given up took it).
    undone = "run add-camera; wait; run undo; wait"
    redo = lab(undone, state="vehicles-apart")
    going = lab(f"{undone}; {follow}", state="vehicles-apart")
    check("a turn with something to redo turns, and ends the redo while it goes",
          vehicle(going, "M1 Abrams").get("heading") != 300 and going.get("can_redo") is False)
    kept = lab(f"{undone}; {follow}; esc; esc up; wait", state="vehicles-apart")
    check("Esc gives a turn up with something to redo: it faces as before",
          kept.get("vehicle_following") is False and vehicle(kept, "M1 Abrams").get("heading") == 300)
    check("and what there was to redo is there still",
          redo.get("can_redo") is True and kept.get("can_redo") is True and kept.get("redo") == redo.get("redo"))
    # Ctrl+Z while it turns: the next frame turns it again, in a step of its own. Esc then leaves nothing of the
    # turn to redo (2026-12-09 review: the turn's own step, undone, was given back, and Ctrl+Y turned it again).
    cut = f"{follow}; run undo; wait; move {on_screen(tank, 90)}; wait"
    going_on = lab(cut, state="vehicles-apart")
    check("a turn goes on after Ctrl+Z", going_on.get("vehicle_following") is True
          and vehicle(going_on, "M1 Abrams").get("heading") != 300 and going_on.get("can_redo") is False)
    cut_up = lab(f"{cut}; esc; esc up; wait; run redo; wait", state="vehicles-apart")
    check("Esc after Ctrl+Z gives it up, and Ctrl+Y cannot turn it again",
          cut_up.get("vehicle_following") is False and vehicle(cut_up, "M1 Abrams").get("heading") == 300
          and cut_up.get("undo") == start.get("undo") and cut_up.get("can_redo") is False)

    # The turn is the vehicle's it began on (2026-12-09 review: R turned whichever vehicle the page showed).
    other = lab(f"{follow}; move {row_of(heli)}; wait; down; up; wait; move {on_screen(tank, 200)}; wait", state="vehicles-apart")
    check("the lab lays out the vehicles' rows", (heli.get("row") or [0, 0, 0, 0])[2] > 0)
    check("showing another vehicle ends the turn, kept",
          other.get("vehicle_following") is False and vehicle(other, "M1 Abrams").get("heading") != 300)
    check("and leaves the other one as it faced", vehicle(other, "UH-60 Black Hawk").get("heading") == 30)

    clear = in_picture(start, 0.85, 0.85)
    farther = in_picture(start, 0.95, 0.85)
    undone = lab(f"run place-vehicle; wait; move {clear}; wait; down; up; wait; run rotate-actors; wait; run undo; wait; "
                 f"move {farther}; wait; move {clear}; wait", state="vehicles-apart")
    check("an undo that takes the turned vehicle away ends the turn",
          len(vehicles(undone)) == 2 and undone.get("vehicle_following") is False)
    check("and turns no other", vehicle(undone, "M1 Abrams").get("heading") == 300
          and vehicle(undone, "UH-60 Black Hawk").get("heading") == 30)

    carried = lab(f"run place-vehicle; wait; move {clear}; wait; run rotate-actors; wait; esc; esc up; wait; "
                  f"move {farther}; wait; move {clear}; wait", state="vehicles-apart")
    check("R while a new vehicle is carried does not turn, and Esc gives it up",
          len(vehicles(carried)) == 2 and carried.get("vehicle_following") is False and carried.get("placing_vehicle") == 0)
    check("leaving the others as they faced", vehicle(carried, "M1 Abrams").get("heading") == 300
          and vehicle(carried, "UH-60 Black Hawk").get("heading") == 30)
    # Another vehicle shown while one is carried: R names the one carried (2026-12-09 review: it named the
    # one the page showed).
    shown = lab(f"run place-vehicle; wait; move {clear}; wait; move {row_of(heli)}; wait; down; up; wait; run rotate-actors; wait",
                state="vehicles-apart")
    new_one = [one for one in vehicles(shown) if one.get("id") == shown.get("placing_vehicle")]
    check("a vehicle carried while another is shown is carried still",
          len(new_one) == 1 and shown.get("shown_vehicle") == heli.get("id") and shown.get("vehicle_following") is False)
    check("and R says to put that one down", len(new_one) == 1 and
          f"Click to put {new_one[0].get('name')} down first" in shown.get("said", "") and "UH-60" not in shown.get("said", ""))

    # A vehicle carried that Ctrl+Z took away, then more undone, and the next vehicle carried given up with Esc:
    # what there was to redo when it was picked comes back (2026-12-09 review: the undo's cut of the placing
    # outlived it, and the next one given up lost the redo).
    redo_camera = lab("run add-camera; wait; run undo; wait", state="vehicles-apart")
    again = lab(f"run add-camera; wait; run place-vehicle; wait; move {clear}; wait; run undo; wait; run undo; wait; "
                f"run place-vehicle; wait; move {clear}; wait; esc; esc up; wait", state="vehicles-apart")
    check("a vehicle given up after an undo took the one before away leaves the redo as it was",
          len(vehicles(again)) == 2 and again.get("placing_vehicle") == 0 and again.get("can_redo") is True
          and again.get("redo") == redo_camera.get("redo"))


def test_dragging_a_vehicle() -> None:
    start = lab("wait", state="vehicles-drag-turn")
    tank, heli = vehicle(start, "M1 Abrams"), vehicle(start, "UH-60 Black Hawk")
    # Settings > Editor: R switches a drag to turning. Esc while the drag turns it (2026-12-09 review: Esc
    # switched the drag to moving halfway, from a place the grab never wrote, and it jumped).
    turning = (f"move {on_screen(tank)}; down; up; wait; run rotate-actors; wait; move {on_screen(tank)}; down; wait; "
               f"move {on_screen(tank, 40)}; wait")
    escaped = lab(f"{turning}; esc; esc up; wait; move {on_screen(tank, 80)}; wait; up; wait", state="vehicles-drag-turn")
    turned = vehicle(escaped, "M1 Abrams")
    check("a vehicle turned by a drag is turned", turned.get("heading") not in (None, 300))
    check("and Esc while the drag is held leaves it where it stands", same_place(turned, tank))
    # The same with the turning grab the first of the session (2026-12-09 review: the check above had a
    # moving grab at the same pixel first, which noted the place the turning grab was to note).
    moved_grab = lab(f"move {on_screen(tank)}; down; wait; up; wait", state="vehicles-drag-turn")
    first = lab(f"run rotate-actors; wait; move {on_screen(tank)}; down; wait; move {on_screen(tank, 40)}; wait; esc; esc up; "
                f"wait; move {on_screen(tank, 80)}; wait; up; wait", state="vehicles-drag-turn")
    turned_first = vehicle(first, "M1 Abrams")
    check("a first grab that turns turns", turned_first.get("heading") not in (None, 300))
    check("and Esc while it is held leaves it where it stands", same_place(turned_first, tank))
    grab, noted = moved_grab.get("vehicle_grab") or [0, 0, 0], first.get("vehicle_grab") or [0, 0, 0]
    check("a grab notes where on the ground it took the vehicle", apart(grab, where(tank)) < 3)
    check("and one that turns notes it too", apart(noted, grab) < 0.001)

    # Let go inside another vehicle: back where it was, with no step left of it (2026-12-09 review: an undo step
    # that changed nothing). "vehicles" has the helicopter near the tank.
    near = lab("wait", state="vehicles")
    tank, heli = vehicle(near, "M1 Abrams"), vehicle(near, "UH-60 Black Hawk")
    into = lab(f"move {on_screen(tank)}; down; wait; move {on_screen(tank, -40, -10)}; wait; move {on_screen(heli)}; wait; "
               f"up; wait", state="vehicles")
    check("a vehicle let go inside another goes back", same_place(vehicle(into, "M1 Abrams"), tank)
          and vehicle(into, "M1 Abrams").get("heading") == 300)
    check("and leaves nothing to undo", into.get("undo") == near.get("undo") and into.get("can_redo") is False)
    # With something to redo first (2026-12-09 review: the drag given up took Ctrl+Y's step with it).
    undone = "run add-camera; wait; run undo; wait"
    redo = lab(undone, state="vehicles")
    check("the lab has something to redo", redo.get("can_redo") is True and redo.get("redo") not in (None, ""))
    into_heli = f"{undone}; move {on_screen(tank)}; down; wait; move {on_screen(tank, -40, -10)}; wait; move {on_screen(heli)}; wait"
    held = lab(into_heli, state="vehicles")
    check("a drag with something to redo moves it, and ends the redo while it goes",
          not same_place(vehicle(held, "M1 Abrams"), tank) and held.get("can_redo") is False)
    kept = lab(f"{into_heli}; up; wait", state="vehicles")
    check("a vehicle let go inside another goes back with something to redo", same_place(vehicle(kept, "M1 Abrams"), tank))
    check("and what there was to redo is there still",
          kept.get("can_redo") is True and kept.get("redo") == redo.get("redo") and kept.get("undo") == redo.get("undo"))
    # Ctrl+Z while the tank is held inside the helicopter: the next frame puts it there again, in a step of its
    # own. Let go, it goes back, and Ctrl+Y cannot put it inside (2026-12-09 review: the drag's own step, undone,
    # was given back to redo: the placement the let-go refuses).
    inside = (f"move {on_screen(tank)}; down; wait; move {on_screen(tank, -40, -10)}; wait; move {on_screen(heli)}; wait; "
              f"run undo; wait")
    still_held = lab(inside, state="vehicles")
    check("a drag goes on after Ctrl+Z", not same_place(vehicle(still_held, "M1 Abrams"), tank)
          and still_held.get("can_redo") is False)
    cut_up = lab(f"{inside}; up; wait; run redo; wait", state="vehicles")
    check("let go inside another after Ctrl+Z, it goes back, and Ctrl+Y cannot put it inside",
          same_place(vehicle(cut_up, "M1 Abrams"), tank) and cut_up.get("undo") == near.get("undo")
          and cut_up.get("can_redo") is False)
    moved = lab(f"move {on_screen(tank)}; down; wait; move {on_screen(tank, 40, 15)}; wait; up; wait", state="vehicles")
    check("a vehicle let go where it is clear stays there, one step",
          not same_place(vehicle(moved, "M1 Abrams"), tank) and moved.get("undo") == "Move vehicle")


def test_the_vehicle_pickers_list() -> None:
    # "vehicle-picker-many": eleven tanks, seven rows shown (2026-12-09 review: the chosen one was scrolled back
    # into view every frame, so the wheel and the scrollbar could not reach the rows past it).
    start = lab("wait", state="vehicle-picker-many")
    models = box(start, "vehicle_models_at")
    check("the picker opens on the first tank", start.get("vehicle_picker") is True and start.get("vehicle_model") == 0)
    check("its list is laid out", models[2] > models[0] and models[3] > models[1])
    middle = middle_of(models)
    wheeled = lab(f"move {middle}; wheel -10; wait; wait", state="vehicle-picker-many")
    check("the wheel scrolls the list of models", wheeled.get("vehicle_models_scroll", 0) > 0)
    last = lab(f"move {middle}; wheel -10; wait; wait; move {(models[0] + models[2]) / 2:.0f},{models[3] - 6:.0f}; down; up; wait",
               state="vehicle-picker-many")
    check("and a click on its last row chooses the last tank", last.get("vehicle_model") == 10)
    keys = lab("; ".join(["arrow-down; arrow-down up"] * 10), state="vehicle-picker-many")
    check("Down to the last tank brings it into view",
          keys.get("vehicle_model") == 10 and keys.get("vehicle_models_scroll", 0) > 0)
    back = lab("; ".join(["arrow-down; arrow-down up"] * 10 + ["arrow-up; arrow-up up"] * 10), state="vehicle-picker-many")
    check("and Up back to the first", back.get("vehicle_model") == 0 and back.get("vehicle_models_scroll", 1) == 0)


def test_vehicles_give_way() -> None:
    # "vehicles-apart": the stand-in makes soldiers and has lights. Select your actor and picking a light end a
    # vehicle's turn with the mouse and put down one carried (2026-12-09 review: the turn went on under them).
    start = lab("wait", state="vehicles-apart")
    tank = vehicle(start, "M1 Abrams")
    follow = f"move {on_screen(tank)}; down; up; wait; run rotate-actors; wait; move {on_screen(tank, 60)}; wait"
    opened = lab(f"{follow}; run add-actor; wait", state="vehicles-apart")
    later = lab(f"{follow}; run add-actor; wait; move {on_screen(tank, 160)}; wait; move {on_screen(tank, 260)}; wait",
                state="vehicles-apart")
    check("Select your actor ends a vehicle's turn with the mouse",
          opened.get("catalog") is True and opened.get("vehicle_following") is False)
    check("which keeps the turn it had", vehicle(opened, "M1 Abrams").get("heading") != 300
          and vehicle(later, "M1 Abrams").get("heading") == vehicle(opened, "M1 Abrams").get("heading"))
    lit = lab(f"{follow}; run add-light; wait; move {on_screen(tank, 160)}; wait", state="vehicles-apart")
    check("so does picking a light", lit.get("vehicle_following") is False
          and vehicle(lit, "M1 Abrams").get("heading") == vehicle(opened, "M1 Abrams").get("heading"))
    clear = in_picture(start, 0.85, 0.85)
    carried = lab(f"run place-vehicle; wait; move {clear}; wait; run add-light; wait; move {in_picture(start, 0.95, 0.85)}; wait",
                  state="vehicles-apart")
    check("picking a light puts down the vehicle carried", carried.get("placing_vehicle") == 0 and len(vehicles(carried)) == 3)


# --- Vehicles' drives. The lab bakes the drives on flat ground with nobody in the
# way (Host::DriveTracksNow); a test reads what the editor drew from the boxes it noted, and holds it to
# what the lab works out on its own (VehiclesJson: each drive's points, where its track has the vehicle).

def drives_of(one: dict) -> list:
    return one.get("drives") or []


def tank_of(result: dict) -> dict:
    return vehicle(result, "M1 Abrams")


def point_at(drive: dict, index: int) -> str:
    """A point of a drive where the picture shows it."""
    x, y = (drive.get("at") or [])[index]
    return f"{x:.0f},{y:.0f}"


def centre(rect: tuple) -> tuple:
    return ((rect[0] + rect[2]) / 2, (rect[1] + rect[3]) / 2)


def screen_apart(a, b) -> float:
    return math.hypot(a[0] - b[0], a[1] - b[1])


def moved_by(before: dict, after: dict) -> tuple:
    return tuple(a - b for a, b in zip(where(after), where(before)))


def test_drawing_a_drive() -> None:
    # "vehicles-apart": the M1 Abrams ahead to the right, a UH-60 far off to the left, the Vehicle page on the tank;
    # the playhead at 240.
    start = lab("wait", state="vehicles-apart")
    tank, heli = tank_of(start), vehicle(start, "UH-60 Black Hawk")
    check("the tank has no drive to begin with", drives_of(tank) == [] and start.get("drive_tool") == 0)
    a, b, c = in_picture(start, 0.35, 0.62), in_picture(start, 0.25, 0.55), in_picture(start, 0.15, 0.58)
    draw_two = f"run draw-drive; wait; move {a}; down; up; wait; move {b}; down; up; wait"

    on = lab("run draw-drive; wait", state="vehicles-apart")
    check("Draw a drive turns the tool on for the vehicle shown", on.get("drive_tool") == tank.get("id"))
    plain = lab(f"move {a}; down; up; wait", state="vehicles-apart")
    check("without the tool a click on the ground makes no drive", drives_of(tank_of(plain)) == [])

    two = lab(draw_two, state="vehicles-apart")
    drawn = drives_of(tank_of(two))
    check("each click on the ground adds a point to one drive", len(drawn) == 1 and drawn[0].get("points") == 2)
    check("the drive sets off at the playhead", bool(drawn) and drawn[0].get("start") == start.get("playhead"))
    check("it lasts as long as its path takes at the tank's own speed",
          bool(drawn) and drawn[0].get("frames", 0) > 60 and drawn[0].get("speed") == 0)
    check("the drive is one undo step", two.get("undo") == "Draw drive")
    check("the tank keeps its mark", same_place(tank_of(two), tank))
    check("and the tool stays on", two.get("drive_tool") == tank.get("id"))

    # With the tool on, a press on a vehicle's own ground is a point of the drive: nothing is taken or dragged.
    pressed = lab(f"run draw-drive; wait; move {on_screen(tank)}; down; wait; move {on_screen(tank, 40)}; wait; up; wait",
                  state="vehicles-apart")
    check("with the tool a press on the tank's ground adds a point", len(drives_of(tank_of(pressed))) == 1 and
          drives_of(tank_of(pressed))[0].get("points") == 1)
    check("and does not drag the tank", same_place(tank_of(pressed), tank))
    other = lab(f"run draw-drive; wait; move {on_screen(heli)}; down; up; wait", state="vehicles-apart")
    check("a click on another vehicle adds a point too, and does not show that one",
          len(drives_of(tank_of(other))) == 1 and other.get("shown_vehicle") == tank.get("id")
          and same_place(vehicle(other, "UH-60 Black Hawk"), heli))

    entered = lab(f"{draw_two}; enter; enter up; wait; move {c}; down; up; wait", state="vehicles-apart")
    check("Enter ends the drawing: the drive stays, the next click adds nothing",
          len(drives_of(tank_of(entered))) == 1 and drives_of(tank_of(entered))[0].get("points") == 2
          and entered.get("drive_tool") == 0)
    twice = lab(f"run draw-drive; wait; move {a}; down; up; wait; move {b}; down; up; down; up; wait; move {c}; down; up; wait",
                state="vehicles-apart")
    check("so does a double click, which adds no point of its own",
          len(drives_of(tank_of(twice))) == 1 and drives_of(tank_of(twice))[0].get("points") == 2
          and twice.get("drive_tool") == 0)
    right = lab(f"run draw-drive; wait; move {a}; down; up; wait; rdown; rup; wait; move {b}; down; up; wait",
                state="vehicles-apart")
    check("and a right click", len(drives_of(tank_of(right))) == 1 and drives_of(tank_of(right))[0].get("points") == 1
          and right.get("drive_tool") == 0)
    # The right button held and moved flies the camera (MGSV Director's keys): the drawing goes on after it.
    flown = lab(f"run draw-drive; wait; move {a}; down; up; wait; rdown; move {b}; wait; move {c}; wait; rup; wait; "
                f"move {b}; down; up; wait", state="vehicles-apart")
    check("but a right drag, flying the camera, does not: the next click is the drive's next point",
          flown.get("drive_tool") == tank.get("id") and len(drives_of(tank_of(flown))) == 1
          and drives_of(tank_of(flown))[0].get("points") == 2)

    # The right button held still while the camera is flown with the keys is no click either: the
    # mouse does not move, but the button was down half a second.
    held = lab("run draw-drive; wait; move " + a + "; down; up; wait; rdown; " + "wait; " * 10 + "rup; wait; move " + b +
               "; down; up; wait", state="vehicles-apart")
    check("nor is the right button held still to fly with the keys: the next click is the drive's next point",
          held.get("drive_tool") == tank.get("id") and len(drives_of(tank_of(held))) == 1
          and drives_of(tank_of(held))[0].get("points") == 2)

    given_up = lab(f"{draw_two}; esc; esc up; wait", state="vehicles-apart")
    check("Esc gives the drive being drawn up whole", drives_of(tank_of(given_up)) == [] and given_up.get("drive_tool") == 0)
    check("with nothing of it to undo or redo",
          given_up.get("undo") == start.get("undo") and given_up.get("can_redo") == start.get("can_redo"))
    undone = "run add-camera; wait; run undo; wait"
    redo = lab(undone, state="vehicles-apart")
    kept = lab(f"{undone}; {draw_two}; esc; esc up; wait", state="vehicles-apart")
    check("Esc gives back what there was to redo before the drive",
          redo.get("can_redo") is True and kept.get("can_redo") is True and kept.get("redo") == redo.get("redo"))
    back = "key backspace; key backspace up; wait"
    one_back = lab(f"{draw_two}; {back}", state="vehicles-apart")
    check("Backspace takes the last point back, and the tool stays on",
          len(drives_of(tank_of(one_back))) == 1 and drives_of(tank_of(one_back))[0].get("points") == 1
          and one_back.get("drive_tool") == tank.get("id"))
    all_back = lab(f"{draw_two}; {back}; {back}; move {c}; down; up; wait", state="vehicles-apart")
    check("Backspace on the last point takes the drive; the next click starts it again",
          len(drives_of(tank_of(all_back))) == 1 and drives_of(tank_of(all_back))[0].get("points") == 1)
    deleted = lab(f"{draw_two}; run unkey; wait", state="vehicles-apart")
    check("Delete while drawing takes the last point back too",
          len(drives_of(tank_of(deleted))) == 1 and drives_of(tank_of(deleted))[0].get("points") == 1)

    # Extend appends points onto the end of a finished drive; Esc while extending keeps the original drive.
    finished_drive = lab(f"{draw_two}; enter; enter up; wait", state="vehicles-apart")
    ext_drive_btn = named(finished_drive, "drive:extend:0")
    check("a drive row has an Extend button", ext_drive_btn[2] > ext_drive_btn[0])
    extended_drive = lab(f"{draw_two}; enter; enter up; wait; move {middle_of(ext_drive_btn)}; down; up; wait; "
                         f"move {c}; down; up; wait; enter; enter up; wait", state="vehicles-apart")
    check("Extend appends new points to the same drive",
          len(drives_of(tank_of(extended_drive))) == 1 and drives_of(tank_of(extended_drive))[0].get("points") == 3)
    cancelled_ext = lab(f"{draw_two}; enter; enter up; wait; move {middle_of(ext_drive_btn)}; down; up; wait; "
                        f"move {c}; down; up; wait; esc; esc up; wait", state="vehicles-apart")
    check("Esc while extending rolls back only the added points and keeps the drive",
          len(drives_of(tank_of(cancelled_ext))) == 1 and drives_of(tank_of(cancelled_ext))[0].get("points") == 2)

    # The user's Ctrl+Z of 2026-12-08 with the walk tool (it read past the end of his walks): the same for drives.
    mid = lab(f"{draw_two}; run undo; wait; wait", state="vehicles-apart")
    check("undo while drawing takes the drive away and the editor goes on", bool(mid) and drives_of(tank_of(mid)) == [])
    fresh = lab(f"{draw_two}; run undo; wait; move {c}; down; up; wait", state="vehicles-apart")
    check("and the tool's next click starts a new drive",
          len(drives_of(tank_of(fresh))) == 1 and drives_of(tank_of(fresh))[0].get("points") == 1)
    again = lab(f"{draw_two}; enter; enter up; wait; run draw-drive; wait; move {c}; down; up; wait", state="vehicles-apart")
    first, second = (drives_of(tank_of(again)) + [{}, {}])[:2]
    check("the tool again draws a second drive, after the first",
          len(drives_of(tank_of(again))) == 2 and second.get("start", 0) >= first.get("start", 0) + first.get("frames", 0))

    late = lab(f"run to-end; wait; {draw_two}", state="vehicles-apart")
    late_drives = drives_of(tank_of(late))
    check("a drive past the end of the film makes the film long enough for it",
          len(late_drives) == 1 and late.get("length") == late_drives[0].get("start", 0) + late_drives[0].get("frames", 0)
          and late.get("length", 0) > start.get("length", 0))

    point = lab(f"{draw_two}; enter; enter up; wait", state="vehicles-apart")
    drive = (drives_of(tank_of(point)) or [{}])[0]
    dragged = lab(f"{draw_two}; enter; enter up; wait; move {point_at(drive, 1)}; down; wait; move {c}; wait; up; wait",
                  state="vehicles-apart")
    moved = (drives_of(tank_of(dragged)) or [{}])[0]
    check("a point of the shown vehicle's drive is dragged along the ground",
          moved.get("points") == 2 and apart(moved.get("where", [[0, 0, 0]] * 2)[1], drive.get("where", [[0, 0, 0]] * 2)[1]) > 1
          and apart(moved.get("where", [[0, 0, 0]])[0], drive.get("where", [[0, 0, 0]])[0]) < 0.001)
    check("in one undo step, the tank left where it stands",
          dragged.get("undo") == "Move drive point" and same_place(tank_of(dragged), tank))
    picked = lab(f"{draw_two}; enter; enter up; wait; move {point_at(drive, 1)}; down; up; wait; run unkey; wait",
                 state="vehicles-apart")
    check("Delete after a click on a point removes that point, and leaves the tank",
          len(drives_of(tank_of(picked))) == 1 and drives_of(tank_of(picked))[0].get("points") == 1
          and len(vehicles(picked)) == 2)


def test_drawing_a_flight() -> None:
    # "vehicle-flight": a UH-60 with a flight of three points 20 m up, from frame 60; the camera looks a little up.
    start = lab("wait", state="vehicle-flight")
    heli = vehicle(start, "UH-60 Black Hawk")
    flight = (drives_of(heli) or [{}])[0]
    check("the lab's helicopter has its flight", flight.get("points") == 3)
    ground = heli.get("y", 0.0)
    a, b = in_picture(start, 0.30, 0.82), in_picture(start, 0.20, 0.76)

    def new_points(result: dict) -> list:
        found = drives_of(vehicle(result, "UH-60 Black Hawk"))
        return found[1].get("where", []) if len(found) == 2 else []

    one = lab(f"run draw-drive; wait; move {a}; down; up; wait", state="vehicle-flight")
    points = new_points(one)
    check("a flight's new point is 30 m over the ground under the pointer, a helicopter's height",
          len(points) == 1 and abs(points[0][1] - (ground + 30)) < 0.01)
    chip = lab("run draw-drive; wait", state="vehicle-flight")
    plus, minus = named(chip, "drive:height+"), named(chip, "drive:height-")
    check("the tool's chip has a height's - and +", plus[2] > plus[0] and minus[2] > minus[0]
          and within(plus, box(chip, "monitor_at")))
    higher = new_points(lab(f"run draw-drive; wait; move {middle_of(plus)}; down; up; wait; move {a}; down; up; wait",
                            state="vehicle-flight"))
    check("+ puts the next point 5 m higher", len(higher) == 1 and abs(higher[0][1] - (ground + 35)) < 0.01)
    lower = new_points(lab(f"run draw-drive; wait; move {middle_of(minus)}; down; up; wait; move {a}; down; up; wait",
                           state="vehicle-flight"))
    check("- 5 m lower", len(lower) == 1 and abs(lower[0][1] - (ground + 25)) < 0.01)
    wheeled = new_points(lab(f"run draw-drive; wait; move {a}; wheel 2; wait; down; up; wait", state="vehicle-flight"))
    check("the wheel over the picture changes the height too", len(wheeled) == 1 and abs(wheeled[0][1] - (ground + 40)) < 0.01)
    both = new_points(lab(f"run draw-drive; wait; move {a}; down; up; wait; move {middle_of(plus)}; down; up; wait; "
                          f"move {b}; down; up; wait", state="vehicle-flight"))
    check("a height changed while drawing is the next point's; the one put down keeps its own",
          len(both) == 2 and abs(both[0][1] - (ground + 30)) < 0.01 and abs(both[1][1] - (ground + 35)) < 0.01)

    # Each point of a flight is drawn up in the air with a stalk down to its shadow on the ground.
    heli_id = heli.get("id")
    point = f"drive-point:{heli_id}:0:0"
    check("opening the vehicle page leaves an unselected flight hidden", named(start, point)[2] == 0)
    track = named(start, f"track:{heli_id}")
    select = f"move {track[0] + 8:.0f},{(track[1] + track[3]) / 2:.0f}; down; up; wait"
    selected = lab(select, state="vehicle-flight")
    lifted, shadow = named(selected, point), named(selected, f"drive-shadow:{heli_id}:0:0")
    check("a flight's point is drawn where it flies", lifted[2] > lifted[0] and
          screen_apart(centre(lifted), flight.get("at", [[0, 0]])[0]) < 2)
    check("with its shadow below it on the ground", shadow[2] > shadow[0] and centre(shadow)[1] > centre(lifted)[1] + 10)
    empty = in_picture(start, 0.18, 0.60)
    deselected = lab(f"{select}; move {empty}; down; up; wait", state="vehicle-flight")
    check("clicking empty ground hides the flight again", named(deselected, point)[2] == 0)

    raise_button, lower_button = named(start, "drive:raise"), named(start, "drive:lower")
    check("the page raises and lowers a flight", within(raise_button, box(start, "properties_at"))
          and within(lower_button, box(start, "properties_at")))
    raised = (drives_of(vehicle(lab(f"move {middle_of(raise_button)}; down; up; wait", state="vehicle-flight"),
                                "UH-60 Black Hawk")) or [{}])[0]
    check("Raise lifts every point of it 5 m", [round(p[1] - q[1], 3) for p, q in zip(raised.get("where", []), flight.get("where", []))]
          == [5.0, 5.0, 5.0])
    lowered = (drives_of(vehicle(lab(f"move {middle_of(lower_button)}; down; up; wait", state="vehicle-flight"),
                                 "UH-60 Black Hawk")) or [{}])[0]
    check("Lower brings them 5 m down", [round(p[1] - q[1], 3) for p, q in zip(lowered.get("where", []), flight.get("where", []))]
          == [-5.0, -5.0, -5.0])
    rolling = named(start, "drive:rolling-start")
    rolled = (drives_of(vehicle(lab(f"move {middle_of(rolling)}; down; up; wait", state="vehicle-flight"),
                                "UH-60 Black Hawk")) or [{}])[0]
    check("Rolling start sets it off at speed", flight.get("rolling_start") is False and rolled.get("rolling_start") is True
          and rolled.get("frames", 0) < flight.get("frames", 0))


def test_a_vehicle_on_its_drive() -> None:
    # "vehicle-drive": the M1 Abrams with a drive of three points from frame 60 (29 m), the playhead at 340.
    start = lab("wait", state="vehicle-drive")
    tank = tank_of(start)
    drive = (drives_of(tank) or [{}])[0]
    track_at, mark_at = tank.get("track_at") or [-1, -1], tank.get("at") or [-1, -1]
    check("the lab has the tank on its drive at the playhead", tank.get("tracked") is True and screen_apart(track_at, mark_at) > 20)
    check("away from the drive's points (the test presses on it there)",
          all(screen_apart(track_at, p) > 14 for p in drive.get("at", [])))
    drawn = named(start, f"vehicle:{tank.get('id')}")
    check("the editor draws it where its track has it, not on its mark", screen_apart(centre(drawn), track_at) < 2)
    mark = named(start, f"vehicle-mark:{tank.get('id')}")
    check("and its mark dim where it set off", screen_apart(centre(mark), mark_at) < 2)
    home = lab("run to-start; wait", state="vehicle-drive")
    check("before its drive it stands on its mark", screen_apart(centre(named(home, f"vehicle:{tank.get('id')}")), mark_at) < 2)

    press = f"{track_at[0]:.0f},{track_at[1]:.0f}"
    to = f"{track_at[0] + 40:.0f},{track_at[1] + 12:.0f}"
    dragged = lab(f"move {press}; down; wait; move {to}; wait; up; wait", state="vehicle-drive")
    after = tank_of(dragged)
    shift = moved_by(tank, after)
    check("a drag of a vehicle with a drive moves it", math.hypot(shift[0], shift[2]) > 0.5 and dragged.get("undo") == "Move vehicle")
    new_points = (drives_of(after) or [{}])[0].get("where", [])
    check("and every point of its drive with it, by as much",
          len(new_points) == 3 and all(apart(tuple(q[i] - p[i] for i in range(3)), shift) < 0.001
                                       for p, q in zip(drive.get("where", []), new_points)))
    check("its drive starts when it did", (drives_of(after) or [{}])[0].get("start") == drive.get("start"))
    alone = lab(f"alt on; move {press}; down; wait; move {to}; wait; up; wait; alt off", state="vehicle-drive")
    check("with Alt held the mark moves alone",
          math.hypot(*moved_by(tank, tank_of(alone))[::2]) > 0.5
          and (drives_of(tank_of(alone)) or [{}])[0].get("where") == drive.get("where"))
    undone = lab(f"move {press}; down; wait; move {to}; wait; up; wait; run undo; wait", state="vehicle-drive")
    check("one undo puts the mark and the drive back", same_place(tank_of(undone), tank)
          and (drives_of(tank_of(undone)) or [{}])[0].get("where") == drive.get("where"))

    # Its speed on its page: the slider's ends are the slowest and the fastest a tank goes.
    speed = named(start, "drive:speed")
    check("the page has the drive's speed", within(speed, box(start, "properties_at")))
    slow = lab(f"move {speed[0] + 1:.0f},{(speed[1] + speed[3]) / 2:.0f}; down; up; wait", state="vehicle-drive")
    fast = lab(f"move {speed[2] - 1:.0f},{(speed[1] + speed[3]) / 2:.0f}; down; up; wait", state="vehicle-drive")
    slow_drive, fast_drive = (drives_of(tank_of(slow)) or [{}])[0], (drives_of(tank_of(fast)) or [{}])[0]
    check("the slowest makes it longer", 0 < slow_drive.get("speed", 0) < 1.5 and slow_drive.get("frames", 0) > drive.get("frames", 0))
    # 29 m is too short for a tank to gather its own 8 m/s (core/drive_plan.h DriveSeconds): asked to go faster
    # it still takes as long, as a real one would. A drive long enough is made quicker (test_drive_lanes).
    check("the fastest is kept, and a drive too short to reach it takes as long as before",
          fast_drive.get("speed", 0) > 18 and fast_drive.get("frames", 0) == drive.get("frames", 0))
    check("each one undo step", slow.get("undo") == "Change drive speed")
    removed = lab(f"move {middle_of(named(start, 'drive:remove'))}; down; up; wait", state="vehicle-drive")
    check("Remove takes the drive away and leaves the tank", drives_of(tank_of(removed)) == [] and same_place(tank_of(removed), tank))

    # "vehicle-drive-tool": the same, the tool on, the playhead inside the drive. A drive drawn now cannot set off
    # while the tank is still on the first: it goes where that one ends (core/drive_plan.h SettleDrives).
    tool = lab("wait", state="vehicle-drive-tool")
    check("the tool's chip is up for the tank", tool.get("drive_tool") == tank.get("id")
          and within(named(tool, "drive:done"), box(tool, "monitor_at")))
    second = lab(f"move {in_picture(tool, 0.30, 0.80)}; down; up; wait", state="vehicle-drive-tool")
    both = drives_of(tank_of(second))
    check("a drive drawn from inside another sets off where that one ends",
          len(both) == 2 and both[1].get("start") == both[0].get("start", 0) + both[0].get("frames", 0)
          and both[0].get("where") == drive.get("where"))


def test_a_vehicles_explosions() -> None:
    near = lab("wait", state="vehicle-reaction")
    x, y, _, _ = named(near, "cue-explode")
    burst = f"move {x+35:.0f},{y+10:.0f}; down; up; wait; wait"
    asked = lab(burst, state="vehicle-reaction")
    check("a nearby soldier gets a choice before any animation is added",
          named(asked, "reaction-add")[2] > 0 and not asked["actors"][0]["clips"])
    accept = burst + f"; move {middle_of(named(asked, 'reaction-add'))}; down; up; wait; wait"
    accepted = lab(accept, state="vehicle-reaction")
    reactions = accepted["actors"][0]["clips"]
    check("the reaction faces the source and begins on the burst", len(reactions) == 1 and
          reactions[0]["label"].endswith("React_Explosion_From_Back_01") and
          reactions[0]["start"] == tank_of(accepted)["cues"][0] == accepted["playhead"])
    undone = lab(accept + "; run undo; wait; wait", state="vehicle-reaction")
    check("undo keeps the explosion without offering the animation again", tank_of(undone)["cues"] == [0]
          and not undone["actors"][0]["clips"] and not named(undone, "reaction-add")[2])
    declined = lab(burst + f"; move {middle_of(named(asked, 'reaction-skip'))}; down; up; wait; wait",
                   state="vehicle-reaction")
    check("declining preserves both tracks", tank_of(declined)["cues"] == [0] and
          not declined["actors"][0]["clips"] and not named(declined, "reaction-add")[2])
    # "vehicle-cue": the tank with two Explode cues (frames 260 and 420), its page and its lane. Explode here
    # puts one at the playhead; a row's Here moves it; its x takes it away; every one is a step of undo.
    start = lab("wait", state="vehicle-cue")
    tank = tank_of(start)
    check("the lab has the tank with its two cues", tank.get("cues") == [260, 420])
    check("a burst on its lane for each", all(named(start, f"cue:{tank.get('id')}:{i}")[2] > 0 for i in range(2)))
    lane = named(start, f"track:{tank.get('id')}")
    check("vehicles have no separate explosion row toggle", named(start, f"effect-open:{tank.get('id')}")[2] == 0)
    for i, frame in enumerate((260, 420)):
        marker = named(start, f"cue:{tank.get('id')}:{i}")
        check("the explosion is a point on the vehicle row",
              lane[1] <= marker[1] < marker[3] <= lane[3] and 0 < marker[2] - marker[0] <= lane[3] - lane[1])
        picked = lab(f"move {middle_of(marker)}; down; up; wait", state="vehicle-cue")
        check("clicking an explosion seeks to its frame", picked.get("playhead") == frame and
              tank_of(picked).get("cues") == [260, 420])
    monitor = lab("run camera-monitor; wait", state="vehicle-cue")
    check("the camera framing monitor opens independently", named(monitor, "camera-monitor")[2] > 0)
    closed = lab("run camera-monitor; wait; run camera-monitor; wait", state="vehicle-cue")
    check("the camera monitor can be closed", named(closed, "camera-monitor")[2] == 0)
    explode = named(start, "cue-explode")
    check("the page has Explode here", explode[2] > explode[0])
    added = lab(f"move {middle_of(explode)}; down; up; wait", state="vehicle-cue")
    check("Explode here puts a cue at the playhead (340), in order", tank_of(added).get("cues") == [260, 340, 420])
    again = lab(f"move {middle_of(explode)}; down; up; wait; move {middle_of(explode)}; down; up; wait", state="vehicle-cue")
    check("and not a second at the same frame", tank_of(again).get("cues") == [260, 340, 420])
    undone = lab(f"move {middle_of(explode)}; down; up; wait; run undo; wait", state="vehicle-cue")
    check("one undo takes it away again", tank_of(undone).get("cues") == [260, 420])
    here = named(start, "cue-here:0")
    moved = lab(f"move {middle_of(here)}; down; up; wait", state="vehicle-cue")
    check("Here moves the first cue to the playhead", tank_of(moved).get("cues") == [340, 420])
    gone = named(start, "cue-remove:0")
    removed = lab(f"move {middle_of(gone)}; down; up; wait", state="vehicle-cue")
    check("the x takes a cue away", tank_of(removed).get("cues") == [420])
    back = lab(f"move {middle_of(gone)}; down; up; wait; run undo; wait", state="vehicle-cue")
    check("and one undo brings it back", tank_of(back).get("cues") == [260, 420])
    # Dragged along the lane (Alt held: where the pointer says): the first burst 60 points on, one step of undo.
    burst = named(start, f"cue:{tank.get('id')}:0")
    bx, by = (burst[0] + burst[2]) / 2, (burst[1] + burst[3]) / 2
    dragged = lab(f"alt on; move {bx:.0f},{by:.0f}; down; move {bx + 30:.0f},{by:.0f}; move {bx + 60:.0f},{by:.0f}; up; wait; alt off",
                  state="vehicle-cue")
    moved_cues = tank_of(dragged).get("cues") or []
    check("a burst dragged along its lane moves its cue", len(moved_cues) == 2 and 260 < moved_cues[0] < 420)
    check("dragging a vehicle cue leaves the playhead where it is", dragged.get("playhead") == start.get("playhead"))
    undragged = lab(f"alt on; move {bx:.0f},{by:.0f}; down; move {bx + 30:.0f},{by:.0f}; move {bx + 60:.0f},{by:.0f}; up; wait; alt off; "
                    f"run undo; wait", state="vehicle-cue")
    check("and one undo puts it back", tank_of(undragged).get("cues") == [260, 420])
    # Clicking a marker selects it for Delete. Undo restores it.
    del_cue = lab(f"move {bx:.0f},{by:.0f}; down; up; wait; run unkey; wait", state="vehicle-cue")
    check("Delete removes the picked explosion marker from the timeline", tank_of(del_cue).get("cues") == [420])
    del_cue_undo = lab(f"move {bx:.0f},{by:.0f}; down; up; wait; run unkey; wait; run undo; wait", state="vehicle-cue")
    check("and one undo restores the deleted explosion marker", tank_of(del_cue_undo).get("cues") == [260, 420])


def test_drive_lanes() -> None:
    # "vehicle-drive-lanes": the tank with a drive from 60, a Marauder with drives from 30 and 400 (91 m, long
    # enough for it to reach its speed and more).
    start = lab("wait", state="vehicle-drive-lanes")
    tank, car = tank_of(start), vehicle(start, "Marauder")
    heli = vehicles(lab("wait", state="vehicle-flight"))[0]
    icons = {item.get("icon") for item in (tank, car, heli)}
    check("the tank, car and helicopter have distinct icons", None not in icons and len(icons) == 3)
    t, c = tank.get("id"), car.get("id")
    bars = {name: named(start, name) for name in (f"drive-bar:{t}:0", f"drive-bar:{c}:0", f"drive-bar:{c}:1")}
    timeline = box(start, "timeline_at")
    check("each drive is a bar on the timeline", all(within(bar, timeline) for bar in bars.values()))
    tank_lane, car_lane = named(start, f"track:{t}"), named(start, f"track:{c}")
    check("in its vehicle's own lane", tank_lane[3] > tank_lane[1] and car_lane[1] >= tank_lane[3] - 1 and
          all(lane[1] - 1 <= centre(bars[name])[1] <= lane[3] + 1
              for name, lane in ((f"drive-bar:{t}:0", tank_lane), (f"drive-bar:{c}:0", car_lane), (f"drive-bar:{c}:1", car_lane))))
    second = drives_of(car)[1] if len(drives_of(car)) == 2 else {}
    bar = bars[f"drive-bar:{c}:1"]
    per_frame = (bar[2] - bar[0]) / max(1, second.get("frames", 1))
    lane_x = bar[0] - second.get("start", 0) * per_frame
    mid = centre(bar)
    check("its bar is as long as the drive lasts", second.get("frames", 0) > 30 and per_frame > 0.2)

    def dragged_to(frame: float) -> str:
        return f"{mid[0] + (frame - second.get('start', 0)) * per_frame:.1f},{mid[1]:.0f}"

    moved = lab(f"move {mid[0]:.1f},{mid[1]:.0f}; down; wait; move {dragged_to(372)}; wait; up; wait", state="vehicle-drive-lanes")
    check("a drag moves the drive's start", near((drives_of(vehicle(moved, "Marauder")) + [{}, {}])[1].get("start"), 372, 1))
    check("in one undo step", moved.get("undo") == "Move drive")
    check("and picks it", moved.get("drive_picked") == [c, 1])
    # The key at 330 is two frames off: it lands on it (core/timeline_snap.h), Alt held it does not.
    snapped = lab(f"move {mid[0]:.1f},{mid[1]:.0f}; down; wait; move {dragged_to(332)}; wait; up; wait", state="vehicle-drive-lanes")
    check("near a key it snaps to it", (drives_of(vehicle(snapped, "Marauder")) + [{}, {}])[1].get("start") == 330)
    free = lab(f"alt on; move {mid[0]:.1f},{mid[1]:.0f}; down; wait; move {dragged_to(332)}; wait; up; wait; alt off",
               state="vehicle-drive-lanes")
    check("Alt held, it goes where the pointer says", near((drives_of(vehicle(free, "Marauder")) + [{}, {}])[1].get("start"), 332, 1))

    # A vehicle drives one drive at a time (core/drive_plan.h SettleDrives): dragged onto the drive before it, a
    # drive waits for that one to end; one slowed until it would run into the next pushes that one along.
    first = (drives_of(car) + [{}])[0]
    first_end = first.get("start", 0) + first.get("frames", 0)
    onto = lab(f"alt on; move {mid[0]:.1f},{mid[1]:.0f}; down; wait; move {dragged_to(first.get('start', 0) + 40)}; wait; up; wait; "
               f"alt off", state="vehicle-drive-lanes")
    waited = drives_of(vehicle(onto, "Marauder")) + [{}, {}]
    check("dragged onto the drive before it, it sets off where that one ends",
          first_end > 40 and waited[1].get("start") == first_end and waited[0].get("start") == first.get("start"))
    check("and stays the one picked", onto.get("drive_picked") == [c, 1])
    first_bar = bars[f"drive-bar:{c}:0"]
    row_y = centre(first_bar)[1]
    past_next = lane_x + (second.get("start", 0) + 100) * per_frame
    pushed = lab(f"alt on; move {first_bar[2] - 2:.1f},{row_y:.0f}; down; wait; move {past_next:.1f},{row_y:.0f}; wait; up; wait; "
                 f"alt off", state="vehicle-drive-lanes")
    slowed = drives_of(vehicle(pushed, "Marauder")) + [{}, {}]
    check("its end dragged past the next drive's start pushes that one along",
          slowed[0].get("start", 0) + slowed[0].get("frames", 0) > second.get("start", 0)
          and slowed[1].get("start") == slowed[0].get("start", 0) + slowed[0].get("frames", 0)
          and slowed[1].get("frames") == second.get("frames"))

    end = f"{bar[2] - 2:.1f},{mid[1]:.0f}"
    shorter = lab(f"move {end}; down; wait; move {bar[2] - 2 - 20 * per_frame:.1f},{mid[1]:.0f}; wait; up; wait",
                  state="vehicle-drive-lanes")
    quick = (drives_of(vehicle(shorter, "Marauder")) + [{}, {}])[1]
    check("its end dragged in makes it go faster", quick.get("speed", 0) > 14 and quick.get("frames", 0) < second.get("frames", 0))
    check("as one undo step", shorter.get("undo") == "Change drive speed")
    longer = lab(f"move {end}; down; wait; move {bar[2] - 2 + 30 * per_frame:.1f},{mid[1]:.0f}; wait; up; wait",
                 state="vehicle-drive-lanes")
    slow = (drives_of(vehicle(longer, "Marauder")) + [{}, {}])[1]
    check("dragged out, slower", 0 < slow.get("speed", 0) < 14 and slow.get("frames", 0) > second.get("frames", 0))
    past = lab(f"move {end}; down; wait; move {bar[0] + 3:.1f},{mid[1]:.0f}; wait; up; wait", state="vehicle-drive-lanes")
    fastest = (drives_of(vehicle(past, "Marauder")) + [{}, {}])[1]
    # It cannot do 91 m in a few frames: it goes as fast as makes the run shortest (faster than that it would
    # spend longer gathering and losing speed than it gains, core/drive_plan.h SpeedForSeconds), and its bar
    # stays as long as that takes.
    check("dragged in past what it can make, it goes as quick as it can, and its bar is as long as that takes",
          14 < fastest.get("speed", 0) <= 33 and 3 < fastest.get("frames", 0) <= quick.get("frames", 0))
    further = lab(f"move {end}; down; wait; move {bar[0] + 3:.1f},{mid[1]:.0f}; wait; move {bar[0] + 1:.1f},{mid[1]:.0f}; wait; "
                  f"up; wait", state="vehicle-drive-lanes")
    check("further in it stays at its shortest",
          (drives_of(vehicle(further, "Marauder")) + [{}, {}])[1].get("frames") == fastest.get("frames"))
    check("a bar's drag leaves the other vehicle's drive as it was",
          (drives_of(tank_of(past)) or [{}])[0].get("start") == (drives_of(tank) or [{}])[0].get("start"))

    jumped = lab(f"move {mid[0]:.1f},{mid[1]:.0f}; down; up; down; up; wait", state="vehicle-drive-lanes")
    check("a double click on a bar goes to the drive's start", jumped.get("playhead") == second.get("start"))
    removed = lab(f"move {mid[0]:.1f},{mid[1]:.0f}; down; up; wait; run unkey; wait", state="vehicle-drive-lanes")
    check("Delete after a click on a bar removes that drive", len(drives_of(vehicle(removed, "Marauder"))) == 1
          and (drives_of(vehicle(removed, "Marauder")) or [{}])[0].get("start") == (drives_of(car) or [{}])[0].get("start"))
    check("and leaves the vehicle", len(vehicles(removed)) == 2 and removed.get("drive_picked") == [0, -1])
    shown = lab(f"move {centre(car_lane)[0]:.0f},{centre(car_lane)[1]:.0f}; down; up; wait", state="vehicle-drive-lanes")
    check("a click on a vehicle's lane name shows it on its page", shown.get("shown_vehicle") == c)
    check("the lab's frame width agrees with the lane", abs(lane_x - (bars[f"drive-bar:{c}:0"][0]
                                                                    - (drives_of(car) or [{}])[0].get("start", 0) * per_frame)) < 2)


def test_a_drive_running_into_something() -> None:
    # "vehicle-drive-clash": the tank's drive from frame 30 runs into a UH-60 standing across its way, past Actor 1.
    start = lab("wait", state="vehicle-drive-clash")
    tank, heli = tank_of(start), vehicle(start, "UH-60 Black Hawk")
    him = (actors(start) or [{}])[0]
    clashes = [one for one in start.get("clashes", []) if one.get("item") == tank.get("id")]
    check("the bake holds the tank where it would run into the helicopter",
          len(clashes) == 1 and clashes[0].get("blocker") == heli.get("id") and clashes[0].get("still") is False)
    warned = [one for one in start.get("drive_warnings", []) if one.get("item") == tank.get("id") and one.get("actor") == him.get("id")]
    check("and tells of the actor it passes through", len(warned) >= 1)
    note = named(start, "drive:clash")
    check("the page says where it stops, and why", within(note, box(start, "properties_at")))
    went = lab(f"move {middle_of(note)}; down; up; wait", state="vehicle-drive-clash")
    check("a click on it goes to where it stops", bool(clashes) and went.get("playhead") == clashes[0].get("frame"))
    warning = named(start, "drive:warning:0")
    check("the page tells of the actor", within(warning, box(start, "properties_at")))
    first_warned = min((one.get("frame", 0) for one in warned), default=-1)
    told = lab(f"move {middle_of(warning)}; down; up; wait", state="vehicle-drive-clash")
    check("a click on that goes to where it reaches him", told.get("playhead") == first_warned)
    track = named(start, f"track:{tank.get('id')}")
    picked = lab(f"move {track[0] + 8:.0f},{(track[1] + track[3]) / 2:.0f}; down; up; wait", state="vehicle-drive-clash")
    marker = named(picked, f"clash:{tank.get('id')}")
    check("the picture marks where it stops", within(marker, box(start, "monitor_at"), slack=20))
    lanes = named(start, f"track:{him.get('id')}"), named(start, f"track:{tank.get('id')}")
    check("the vehicles' lanes come after the actors'", lanes[0][3] > lanes[0][1] and lanes[1][1] >= lanes[0][3] - 1)


def test_the_drive_tool_gives_way() -> None:
    # "vehicle-walk": Actor 1 on his mark, the tank ahead to his right; the Actor page on him.
    start = lab("wait", state="vehicle-walk")
    clear = in_picture(start, 0.40, 0.86)
    walk_then = lab(f"run draw-drive; wait; run draw-walk; wait; move {clear}; down; up; wait", state="vehicle-walk")
    check("the walk tool ends the drive tool", walk_then.get("drive_tool") == 0 and len(walks(walk_then)) == 1
          and drives_of(tank_of(walk_then)) == [])
    drive_then = lab(f"run draw-walk; wait; run draw-drive; wait; move {clear}; down; up; wait", state="vehicle-walk")
    check("and the drive tool the walk tool", drive_then.get("drive_tool") == tank_of(start).get("id")
          and walks(drive_then) == [] and len(drives_of(tank_of(drive_then))) == 1)

    apart_ = lab("wait", state="vehicles-apart")
    lit = lab("run draw-drive; wait; run add-light; wait", state="vehicles-apart")
    check("picking a light ends the drive tool", lit.get("drive_tool") == 0)
    gone = lab(f"run draw-drive; wait; move {in_picture(apart_, 0.35, 0.62)}; down; up; wait; run remove-vehicle; wait",
               state="vehicles-apart")
    check("removing the vehicle ends its drive tool", gone.get("drive_tool") == 0 and len(vehicles(gone)) == 1)

    gun = lab("wait", state="vehicle-gun")
    check("a gun's page has no Draw a drive", named(gun, "drive:draw") == (0, 0, 0, 0) and len(vehicles(gun)) == 1)
    tried = lab("run draw-drive; wait", state="vehicle-gun")
    check("and the action says it stays where it is put",
          tried.get("drive_tool") == 0 and "stays where it is put" in tried.get("said", ""))
    tank_page = lab("wait", state="vehicle-drive")
    check("a tank's page has Draw a drive", within(named(tank_page, "drive:draw"), box(tank_page, "properties_at")))


def test_the_panels_edges() -> None:
    # The outliner's right edge, the properties panel's left edge and the timeline's top drag their
    # panel's size; a double click gives it back to the layout. The top bar is the window's title
    # bar and keeps its height.
    start = lab("wait")
    outliner, properties, timeline = box(start, "outliner_at"), box(start, "properties_at"), box(start, "timeline_at")
    check("the panels are where the layout puts them, with no size of their own",
          outliner[2] > 0 and properties[0] > outliner[2] and timeline[1] > 0 and start.get("panel_sizes") == [0, 0, 0])
    scale = float(SCALE)
    middle_y = (outliner[1] + outliner[3]) / 2
    left_edge, right_edge, top_edge = outliner[2], properties[0], timeline[1]
    picture_x = (outliner[2] + properties[0]) / 2
    left_at = f"{left_edge + 1:.0f},{middle_y:.0f}"
    right_at = f"{right_edge - 2:.0f},{middle_y:.0f}"
    top_at = f"{picture_x:.0f},{top_edge + 2:.0f}"

    # Under the pointer the edge says it can be dragged; elsewhere nothing changes.
    check("over the outliner's edge the pointer is a sideways resize", lab(f"move {left_at}; wait").get("cursor") == "resize-ew")
    check("over the properties' edge too", lab(f"move {right_at}; wait").get("cursor") == "resize-ew")
    check("over the timeline's top the pointer resizes up and down", lab(f"move {top_at}; wait").get("cursor") == "resize-ns")
    check("over the picture it is the arrow", lab(f"move {picture_x:.0f},{middle_y:.0f}; wait").get("cursor") == "arrow")

    # A drag puts the edge where the pointer goes, live, and keeps the size in units when let go.
    held = lab(f"move {left_at}; down; move {left_edge + 21:.0f},{middle_y:.0f}; move {left_edge + 41:.0f},{middle_y:.0f}")
    check("the outliner follows the drag before it is let go", near(int(box(held, "outliner_at")[2]), int(left_edge + 40)))
    check("and the pointer stays a resize while held", held.get("cursor") == "resize-ew")
    left = lab(f"move {left_at}; down; move {left_edge + 21:.0f},{middle_y:.0f}; move {left_edge + 41:.0f},{middle_y:.0f}; up")
    check("a dragged outliner keeps its width", near(int(box(left, "outliner_at")[2]), int(left_edge + 40)))
    check("kept in units, at the editor's scale", near(left.get("panel_sizes", [0])[0], round((left_edge + 40) / scale)))
    right = lab(f"move {right_at}; down; move {right_edge - 32:.0f},{middle_y:.0f}; move {right_edge - 62:.0f},{middle_y:.0f}; up")
    wide = box(right, "properties_at")
    check("a dragged properties panel keeps its width", near(int(wide[2] - wide[0]), int(properties[2] - properties[0] + 60)))
    check("its size kept", near(right.get("panel_sizes", [0, 0])[1], round((properties[2] - properties[0] + 60) / scale)))
    taller = lab(f"move {top_at}; down; move {picture_x:.0f},{top_edge - 28:.0f}; move {picture_x:.0f},{top_edge - 48:.0f}; up")
    tall = box(taller, "timeline_at")
    check("a dragged timeline keeps its height", near(int(tall[3] - tall[1]), int(timeline[3] - timeline[1] + 50)))
    check("its size kept", near(taller.get("panel_sizes", [0, 0, 0])[2], round((timeline[3] - timeline[1] + 50) / scale)))
    check("the timeline's edge is above its buttons: the playhead stays", taller.get("playhead") == start.get("playhead"))
    check("the top bar keeps its height", box(taller, "top_at")[3] == box(start, "top_at")[3])

    # A press that does not move is no drag; a drag stops where the panel's content needs it to.
    still = lab(f"move {left_at}; down; up; wait")
    check("a click on an edge leaves the size to the layout", still.get("panel_sizes") == [0, 0, 0])
    least = lab(f"move {left_at}; down; move {left_edge - 40:.0f},{middle_y:.0f}; move 5,{middle_y:.0f}; up")
    check("the outliner is no narrower than its rows need (200 units)",
          least.get("panel_sizes", [0])[0] == 200 and near(int(box(least, "outliner_at")[2]), round(200 * scale)))
    # The sides together take at most 55 percent of the width before the frame is fitted; the
    # properties panel's drag stops there, the outliner as it was.
    most = lab(f"move {right_at}; down; move {right_edge - 100:.0f},{middle_y:.0f}; move 5,{middle_y:.0f}; up")
    room = math.floor(start.get("width", 0) * 0.55) - (outliner[2] - outliner[0])
    check("a drag stops where the picture keeps its share of the width",
          near(most.get("panel_sizes", [0, 0])[1], round(room / scale)))

    # A double click on the edge gives the panel back the size it takes by itself.
    moved = f"{left_edge + 41:.0f},{middle_y:.0f}"
    reset = lab(f"move {left_at}; down; move {left_edge + 21:.0f},{middle_y:.0f}; move {moved}; up; wait; wait; wait; wait; "
                f"wait; wait; wait; down; up; down; up; wait")
    check("a double click on a sized edge gives its size back",
          reset.get("panel_sizes") == [0, 0, 0] and near(int(box(reset, "outliner_at")[2]), int(left_edge)))


def rig_choice(result: dict, index: int) -> str:
    """The middle of a Mode choice of the Camera page's Actor section: 0 Own, 1 Watch, 2 Follow, 3 Eyes."""
    return along(box(result, "rig_mode_at"), (index + 0.5) / 4)


def rig_list_row(result: dict, index: int) -> str:
    """The middle of a row of the list the actor's box opens: 0 None, then the film's actors."""
    left, top, right, bottom = box(result, "rig_list_at")
    rows = 3                     # None, Actor 1, Actor 2 in the lab's camera states
    pad = 6 * float(SCALE)       # the list's padding, above and below
    gap = 8 * float(SCALE)       # between its rows
    height = (bottom - top - 2 * pad - (rows - 1) * gap) / rows
    return f"{left + (right - left) * 0.3:.0f},{top + pad + index * (height + gap) + height / 2:.0f}"


def test_a_camera_that_works_with_an_actor() -> None:
    # Idea 7 of the actor ideas (2026-12-08): a camera that watches an actor, rides with him or sees
    # through his eyes, chosen on the Camera page (core/camera_rig.h).
    start = lab("wait", state="camera-rig-own")
    first, second = (actor.get("id") for actor in actors(start)[:2])
    check("the Camera page shows the Actor section",
          box(start, "rig_mode_at")[2] > box(start, "rig_mode_at")[0] and box(start, "rig_actor_at")[3] > 0)
    watched = lab(f"move {rig_choice(start, 1)}; down; up; wait", state="camera-rig-own")
    check("Watch takes the film's actor with a mark", watched.get("rig") == "watch" and watched.get("subject") == first)
    check("and marks each of its keys with where he stands", watched.get("anchored") == 4)
    check("in one step of undo", watched.get("undo") == "Watch Actor 1")
    undone = lab(f"move {rig_choice(start, 1)}; down; up; wait; run undo", state="camera-rig-own")
    check("which an undo takes back",
          undone.get("rig") == "own" and undone.get("subject") == 0 and undone.get("anchored") == 0)

    shown = lab("wait", state="camera-watch")
    follows = lab(f"move {rig_choice(shown, 2)}; down; up; wait", state="camera-watch")
    check("Follow rides with the same actor, its keys marked as they were",
          follows.get("rig") == "follow" and follows.get("subject") == first and follows.get("anchored") == 4)
    eyes = lab(f"move {rig_choice(shown, 3)}; down; up; wait", state="camera-watch")
    check("Eyes sees through his", eyes.get("rig") == "eyes" and eyes.get("subject") == first)
    own = lab(f"move {rig_choice(shown, 0)}; down; up; wait", state="camera-watch")
    check("Own flies its keys, and keeps the actor for later", own.get("rig") == "own" and own.get("subject") == first)

    actor_box = middle_of(box(shown, "rig_actor_at"))
    opened = lab(f"move {actor_box}; down; up; wait", state="camera-watch")
    check("the actor's box opens a list of the film's actors", box(opened, "rig_list_at")[3] > box(opened, "rig_list_at")[1])
    other = lab(f"move {actor_box}; down; up; wait; move {rig_list_row(opened, 2)}; down; up; wait", state="camera-watch")
    check("a click on another actor watches him", other.get("rig") == "watch" and other.get("subject") == second)
    check("and his keys are not marked where the film does not place him (Actor 2 has no mark)",
          other.get("anchored") == 0)
    nobody = lab(f"move {actor_box}; down; up; wait; move {rig_list_row(opened, 0)}; down; up; wait", state="camera-watch")
    check("None makes it a camera of its own, with nobody",
          nobody.get("rig") == "own" and nobody.get("subject") == 0)

    empty = lab("wait", state="camera-rig-empty")
    tried = lab(f"move {rig_choice(empty, 1)}; down; up; wait", state="camera-rig-empty")
    check("without actors in the film the section does nothing", tried.get("rig") == "own" and tried.get("subject") == 0)

    keyed = lab("run key; wait", state="camera-watch")
    check("a key set while it watches him is marked with where he is",
          keyed.get("keys") == [0, 150, 240, 330, 540] and keyed.get("anchored") == 5)


# --- An actor's own menu, his copies, his performances copied and moved, recast, poses and stars
# ---
# "actor-cast": Actor 1, a new soldier of a kind (Enemy
# Assault) on a mark with two performances (90 for 96 frames, 260 for 190), Actor 2 a soldier of the level
# to the right; the playhead at 240 of 600; the stand-in makes soldiers. Its states "actor-menu", "actor-time",
# "keep-pose", "browser-shelf" and "browser-poses" begin from it.

def named(result: dict, name: str) -> tuple:
    """A control the editor noted where it stood (DirectorUi::boxes), as (left, top, right, bottom)."""
    x, y, w, h = (result.get("boxes") or {}).get(name) or [0, 0, 0, 0]
    return (x, y, x + w, y + h)


def on_him(result: dict) -> str:
    """Actor 1 in the picture of "actor-cast"."""
    return in_picture(result, 0.49, 0.56)


def starts(actor: dict) -> list:
    return [clip.get("start") for clip in actor.get("clips", [])]


def block(result: dict, item: int, frame: float) -> str:
    """A point of an actor's track on the timeline, at a frame."""
    head = named(result, f"track:{item}")
    return f"{LANE_X + LANE_FRAME * frame:.1f},{(head[1] + head[3]) / 2:.0f}"


def test_an_actors_menu() -> None:
    start = lab("wait", state="actor-cast")
    one, two = (actors(start) + [{}, {}])[:2]
    right_click = f"move {on_him(start)}; wait; rdown; rup; wait; wait"
    opened = lab(right_click, state="actor-cast")
    menu = box(opened, "actor_menu_at")
    check("a right click on an actor in the picture opens his menu", opened.get("actor_menu") == one.get("id"))
    check("small, beside the pointer and all on the screen",
          0 < menu[2] - menu[0] < 320 and menu[0] >= 0 and menu[1] >= 0 and menu[2] <= 1551 and menu[3] <= 845)
    rows = ("rename", "visible", "perform", "walk", "take", "duplicate", "copy", "paste", "time", "recast", "pose", "remove")
    # (A menu row's box reaches a little past the menu's edges, into its padding.)
    check("with his actions in it", all(within(named(opened, f"menu:{row}"), menu, slack=4) for row in rows))

    held = lab(f"move {on_him(start)}; wait; rdown; wait; wait; wait; wait; wait; wait; wait; wait; rup; wait; wait",
               state="actor-cast")
    check("held down longer, the right button is the camera's flight: no menu", held.get("actor_menu") == 0)
    x, y = (int(v) for v in on_him(start).split(","))
    moved = lab(f"move {x},{y}; wait; rdown; move {x + 40},{y + 10}; rup; wait; wait", state="actor-cast")
    check("moved while down, no menu either", moved.get("actor_menu") == 0)
    nobody = lab(f"move {in_picture(start, 0.15, 0.25)}; wait; rdown; rup; wait; wait", state="actor-cast")
    check("a right click on nobody opens nothing", nobody.get("actor_menu") == 0)

    row = middle_of(named(start, f"outliner:{two.get('id')}"))
    from_row = lab(f"move {row}; wait; rdown; rup; wait; wait", state="actor-cast")
    check("a right click on his row of the outliner opens his menu", from_row.get("actor_menu") == two.get("id"))
    head = middle_of(named(start, f"track:{one.get('id')}"))
    from_track = lab(f"move {head}; wait; rdown; rup; wait; wait", state="actor-cast")
    check("and on his track of the timeline", from_track.get("actor_menu") == one.get("id"))
    lane = block(start, one.get("id", 0), 520)
    from_lane = lab(f"move {lane}; wait; rdown; rup; wait; wait", state="actor-cast")
    check("anywhere along it", from_lane.get("actor_menu") == one.get("id"))

    hidden = lab(f"{right_click}; move {middle_of(named(opened, 'menu:visible'))}; down; up; wait; wait", state="actor-cast")
    check("Visible hides him, one undo step",
          bool(actors(hidden)) and actors(hidden)[0].get("hidden") is True and hidden.get("undo") == "Hide actor")
    check("and the menu closes", hidden.get("actor_menu") == 0)
    closed = lab(f"{right_click}; esc; esc up; wait; wait", state="actor-cast")
    check("Esc closes it", closed.get("actor_menu") == 0 and closed.get("undo") == start.get("undo"))
    # Regression (2026-12-09): Esc left an open menu up and closed what was behind it.
    behind = lab(f"run animations; wait; {right_click}; esc; esc up; wait; wait", state="actor-cast")
    check("and only it: the browser behind it stays open", behind.get("actor_menu") == 0 and behind.get("browser_open") is True)
    removed = lab(f"{right_click}; move {middle_of(named(opened, 'menu:remove'))}; down; up; wait; wait", state="actor-cast")
    check("Remove takes him out of the film, one undo step",
          [a.get("name") for a in actors(removed)] == ["Actor 2"] and removed.get("undo") == "Remove Actor 1")
    # The shown state: the menu opened in the middle of the picture.
    shown = lab("wait", state="actor-menu")
    check("the actor-menu state shows his menu", shown.get("actor_menu") == one.get("id"))
    check("Paste and Put a pose are there, greyed: nothing is copied, no pose kept",
          named(shown, "menu:paste")[2] > 0 and named(shown, "menu:pose")[2] > 0)


def test_duplicating_an_actor() -> None:
    start = lab("wait", state="actor-cast")
    one = actors(start)[0] if actors(start) else {}
    opened = lab(f"move {on_him(start)}; wait; rdown; rup; wait; wait", state="actor-cast")
    duplicate = middle_of(named(opened, "menu:duplicate"))
    made = lab(f"move {on_him(start)}; wait; rdown; rup; wait; wait; move {duplicate}; down; up; wait; {ARRIVE}; wait",
               state="actor-cast")
    cast = actors(made)
    copy = cast[2] if len(cast) == 3 else {}
    check("Duplicate adds a copy of him", len(cast) == 3 and copy.get("name") == "Actor 3")
    check("of his kind", copy.get("kit") == one.get("kit") and bool(one.get("kit")))
    check("with his performances", [(c.get("label"), c.get("start"), c.get("length")) for c in copy.get("clips", [])] ==
          [(c.get("label"), c.get("start"), c.get("length")) for c in one.get("clips", [])] and len(one.get("clips", [])) == 2)
    check("set down a metre beside him, on a mark", copy.get("marked") is True and 0.9 < apart(feet(copy), feet(one)) < 1.1)
    check("a soldier of his kind is made on that mark", copy.get("soldier", "") != "" and made.get("made") == 2)
    check("one undo step", made.get("undo") == "Duplicate actor")
    undone = lab(f"move {on_him(start)}; wait; rdown; rup; wait; wait; move {duplicate}; down; up; wait; {ARRIVE}; "
                 "run undo; wait", state="actor-cast")
    check("which one undo takes away", [a.get("name") for a in actors(undone)] == ["Actor 1", "Actor 2"])

    keyed = lab("ctrl on; key d; key d up; ctrl off; wait", state="actor-cast")
    check("Ctrl+D duplicates the actor the Actor page shows", len(actors(keyed)) == 3 and actors(keyed)[2].get("kit") == one.get("kit"))
    two = actors(start)[1] if len(actors(start)) > 1 else {}
    level = lab(f"move {middle_of(named(start, 'outliner:' + str(two.get('id'))))}; down; up; wait; "
                "ctrl on; key d; key d up; ctrl off; wait", state="actor-cast")
    check("one of the level's own soldiers is not copied, and the editor says why",
          len(actors(level)) == 2 and "level's own soldiers" in level.get("said", ""))


def test_copying_performances() -> None:
    start = lab("wait", state="actor-cast")
    one, two = (actors(start) + [{}, {}])[:2]
    first, second = block(start, one.get("id", 0), 138), block(start, one.get("id", 0), 355)
    run = f"move {first}; down; up; wait; shift on; move {second}; down; up; shift off; wait"
    picked = lab(run, state="actor-cast")
    check("Shift+click picks a run of his performances", picked.get("clip_run") == [one.get("id"), 0, 1])
    copied = lab(f"{run}; ctrl on; key c; key c up; ctrl off; wait", state="actor-cast")
    check("Ctrl+C copies the run", copied.get("copied") == 2 and copied.get("said", "").startswith("Copied 2 performances"))
    check("and changes nothing", copied.get("undo") == start.get("undo"))

    row = middle_of(named(start, f"outliner:{two.get('id')}"))
    paste = f"{run}; ctrl on; key c; key c up; ctrl off; wait; move {row}; down; up; wait; ctrl on; key v; key v up; ctrl off; wait"
    pasted = lab(paste, state="actor-cast")
    his = actors(pasted)[1] if len(actors(pasted)) > 1 else {}
    check("Ctrl+V puts them on the picked actor from the playhead, as far apart as they were",
          starts(his) == [240, 410] and [c.get("length") for c in his.get("clips", [])] == [96, 190])
    check("the same performances", [c.get("label") for c in his.get("clips", [])] == [c.get("label") for c in one.get("clips", [])])
    check("one undo step, the run pasted picked", pasted.get("undo") == "Paste performances"
          and pasted.get("clip_run") == [two.get("id"), 0, 1])
    undone = lab(f"{paste}; run undo; wait", state="actor-cast")
    check("which one undo takes away", len(actors(undone)) > 1 and actors(undone)[1].get("clips") == [])
    # Pasted again over them: the first begins where the one there ends, cut short at the next (as a clip
    # dropped there does); the second finds no room, and the editor says so.
    again = lab(f"{paste}; ctrl on; key v; key v up; ctrl off; wait", state="actor-cast")
    check("pasted over his own, what finds no room is left out, and the editor says so",
          len(actors(again)) > 1 and starts(actors(again)[1]) == [240, 336, 410] and "found no room" in again.get("said", ""))

    gone = lab(f"{run}; key delete; key delete up; wait", state="actor-cast")
    check("Delete takes the run away, one undo step", bool(actors(gone)) and actors(gone)[0].get("clips") == []
          and gone.get("undo") == "Remove performances")

    opened = lab(f"move {on_him(start)}; wait; rdown; rup; wait; wait", state="actor-cast")
    by_menu = lab(f"move {on_him(start)}; wait; rdown; rup; wait; wait; move {middle_of(named(opened, 'menu:copy'))}; "
                  "down; up; wait", state="actor-cast")
    check("his menu's Copy his performances copies all of them", by_menu.get("copied") == 2)

    # Regression (2026-12-09): Ctrl+C, Ctrl+V and Ctrl+Z while typing in a field were the editor's,
    # not the field's (core/keymap.h FieldKeepsChord).
    typing = lab("wait; ctrl on; key c; key c up; key z; key z up; ctrl off; wait", state="keep-pose")
    check("while a field has the keyboard, Ctrl+C copies no performance", typing.get("typing") is True
          and typing.get("copied") == 0)
    check("and Ctrl+Z undoes nothing of the film", typing.get("undo") == lab("wait", state="keep-pose").get("undo"))


def test_moving_an_actor_in_time() -> None:
    start = lab("wait", state="actor-time")
    check("Move in time is open for him", start.get("time_open") is True and starts(actors(start)[0]) == [90, 260])
    click = lambda name: f"move {middle_of(named(start, name))}; down; up; wait"
    later = lab(click("time:+1s"), state="actor-time")
    check("+1 s moves all he does a second later, one undo step",
          starts(actors(later)[0]) == [150, 320] and later.get("undo") == "Move performances in time")
    check("and the other actor stays", actors(later)[1].get("clips") == [])
    frame = lab(click("time:-1f"), state="actor-time")
    check("-1 frame a frame earlier", starts(actors(frame)[0]) == [89, 259])
    twice = lab(f"{click('time:-1s')}; {click('time:-1s')}", state="actor-time")
    check("no earlier than the film's start", starts(actors(twice)[0]) == [0, 170])
    thrice = lab(f"{click('time:-1s')}; {click('time:-1s')}; {click('time:-1s')}", state="actor-time")
    check("and from there, the editor says so", starts(actors(thrice)[0]) == [0, 170] and "start already" in thrice.get("said", ""))
    back = lab(f"{click('time:+1s')}; run undo; wait", state="actor-time")
    check("one undo puts him back", starts(actors(back)[0]) == [90, 260])
    end = lab(f"{click('time:+1s')}; {click('time:+1s')}; {click('time:+1s')}", state="actor-time")
    check("moved past the film's end (600), the film grows with him",
          end.get("length") == 630 and starts(actors(end)[0]) == [270, 440])

    field = named(start, "time:field")
    drag = (f"move {middle_of(field)}; down; move {field[0] + (field[2] - field[0]) * 0.5 + 20:.0f},{(field[1] + field[3]) / 2:.0f}; "
            f"move {field[0] + (field[2] - field[0]) * 0.5 + 40:.0f},{(field[1] + field[3]) / 2:.0f}; wait; up; wait")
    dragged = lab(drag, state="actor-time")
    moved = starts(actors(dragged)[0])
    check("dragging its field sideways moves him later", len(moved) == 2 and moved[0] > 90 and moved[1] - moved[0] == 170)
    undone = lab(f"{drag}; run undo; wait", state="actor-time")
    check("and the whole drag is one undo step", starts(actors(undone)[0]) == [90, 260])

    cast = lab("wait", state="actor-cast")
    opened = lab(f"move {on_him(cast)}; wait; rdown; rup; wait; wait", state="actor-cast")
    by_menu = lab(f"move {on_him(cast)}; wait; rdown; rup; wait; wait; move {middle_of(named(opened, 'menu:time'))}; "
                  "down; up; wait", state="actor-cast")
    check("his menu's Move in time opens it", by_menu.get("time_open") is True)
    closed = lab("esc; esc up; wait", state="actor-time")
    check("Esc closes it", closed.get("time_open") is False)


def test_recasting_an_actor() -> None:
    start = lab("wait", state="actor-cast")
    one = actors(start)[0] if actors(start) else {}
    open_menu = f"move {on_him(start)}; wait; rdown; rup; wait; wait"
    opened = lab(open_menu, state="actor-cast")
    recast_row = middle_of(named(opened, "menu:recast"))
    listed = lab(f"{open_menu}; move {recast_row}; wait; wait", state="actor-cast")
    engineer = named(listed, "recast:3")   # the stand-in's fourth kind: Enemy Engineer
    check("Recast as lists the kinds the level makes", engineer[2] > engineer[0] and named(listed, "recast:21")[2] > 0)
    choose = f"{open_menu}; move {recast_row}; wait; wait; move {(engineer[0] + 20):.0f},{(engineer[1] + engineer[3]) / 2:.0f}; down; up; wait"
    recast = lab(f"{choose}; {ARRIVE}; wait", state="actor-cast")
    him = actors(recast)[0] if actors(recast) else {}
    check("a kind chosen makes him that kind, one undo step",
          him.get("kit", "").endswith("PDAISC_Enemy_Engineer_SP") and recast.get("undo") == "Recast actor")
    check("played by a new soldier of it, on his mark",
          him.get("soldier", "") not in ("", one.get("soldier")) and recast.get("made") == 2 and feet(him) == feet(one))
    check("keeping his performances", him.get("clips") == one.get("clips"))
    back = lab(f"{choose}; {ARRIVE}; wait; run undo; wait; {ARRIVE}; wait", state="actor-cast")
    was = actors(back)[0] if actors(back) else {}
    check("one undo makes him his kind again, played by a soldier of it",
          was.get("kit") == one.get("kit") and was.get("soldier") == one.get("soldier") and back.get("made") == 2)

    played_by = named(start, "played-by")
    listed = lab(f"move {middle_of(played_by)}; down; up; wait; wait", state="actor-cast")
    kind = named(listed, "played-by-kind:5")   # Friendlies Assault US
    check("Played by lists the kinds too, under the level's soldiers", kind[2] > kind[0] and kind[1] > played_by[3])
    chosen = lab(f"move {middle_of(played_by)}; down; up; wait; wait; move {middle_of(kind)}; down; up; wait; {ARRIVE}; wait",
                 state="actor-cast")
    him = actors(chosen)[0] if actors(chosen) else {}
    check("and a kind chosen there recasts him", him.get("kit", "").endswith("PDAISC_Friendlies_Assault_US")
          and chosen.get("undo") == "Recast actor" and him.get("soldier", "") != "")


def test_an_actors_weapon() -> None:
    start = lab("wait", state="actor-cast")
    one = actors(start)[0] if actors(start) else {}
    row = named(start, "weapon")
    check("the Actor page has a Weapon row under Played by, his kit's own to begin with",
          row[2] > row[0] and row[1] >= named(start, "played-by")[3] and one.get("weapon") == "")
    open_list = f"move {middle_of(row)}; down; up; wait; wait"
    listed = lab(open_list, state="actor-cast")
    none, guns = named(listed, "weapon:none"), named(listed, "weapon-group:3")   # machine guns
    check("its list offers his kit's own, empty hands and the game's weapons by kind",
          named(listed, "weapon:kit")[2] > 0 and none[1] > row[3] and guns[1] > none[3])
    unarmed = lab(f"{open_list}; move {middle_of(none)}; down; up; wait", state="actor-cast")
    him = actors(unarmed)[0] if actors(unarmed) else {}
    check("Unarmed chosen is the film's, one undo step", him.get("weapon") == "none" and unarmed.get("undo") == "Disarm actor")
    back = lab(f"{open_list}; move {middle_of(none)}; down; up; wait; run undo; wait", state="actor-cast")
    check("and undo gives him his kit's own again", (actors(back)[0] if actors(back) else {}).get("weapon") == "")

    open_guns = f"{open_list}; move {middle_of(guns)}; wait; wait; wait"
    kind = lab(open_guns, state="actor-cast")
    gun = named(kind, "weapon-item:3:0")
    check("a kind opens its weapons beside it (to the left: the page is at the window's right edge)",
          gun[2] > gun[0] and (gun[2] <= guns[0] + 12 or gun[0] >= guns[2] - 12))
    armed = lab(f"{open_guns}; move {(gun[0] + 20):.0f},{(gun[1] + gun[3]) / 2:.0f}; wait; down; up; wait", state="actor-cast")
    him = actors(armed)[0] if actors(armed) else {}
    check("a weapon chosen there is the film's for him, by its path",
          "/MG/" in him.get("weapon", "") and him.get("weapon", "").endswith("_Ability") and armed.get("undo") == "Give actor a weapon")
    check("and nothing else of him changes", him.get("kit") == one.get("kit") and him.get("soldier") == one.get("soldier"))


def test_poses() -> None:
    kept = lab("enter; enter up; wait", state="keep-pose")
    poses = (kept.get("shelf") or {}).get("poses", [])
    check("Keep a pose keeps the moment at the playhead under the name offered",
          poses == [{"name": "Pose 1", "clip": "AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Front_01", "moment": 30}])
    check("and closes", kept.get("keep_pose_open") is False)
    named_pose = lab("type Crouched aim; wait; enter; enter up; wait", state="keep-pose")
    check("a name typed is its name", [p.get("name") for p in (named_pose.get("shelf") or {}).get("poses", [])] == ["Crouched aim"])
    start = lab("wait", state="keep-pose")
    button = lab(f"move {middle_of(named(start, 'keep-pose'))}; down; up; wait", state="keep-pose")
    check("its button keeps it too", len((button.get("shelf") or {}).get("poses", [])) == 1)

    cast = lab("wait", state="actor-cast")
    first = block(cast, actors(cast)[0].get("id", 0), 138)
    picked = lab(f"move {first}; down; up; wait; wait", state="actor-cast")
    # Regression (2026-12-09, found in the lab's shot): on the clip's own line the button cut its name
    # short ("Stumble from front 1, 1.6..."). It stands at the end of the Freeze frame row, past its switch.
    keep, hold = box(picked, "keep_pose_at"), box(picked, "clip_hold_at")
    check("Keep as a pose stands on the Freeze frame row, past its switch and its On or Off",
          keep[2] > keep[0] and hold[1] <= (keep[1] + keep[3]) / 2 <= hold[3] and keep[0] >= hold[2] + 30)
    # And on a narrower page (1600 by 900 at 100 %, found in the lab's shot) it went over the switch's
    # Off ("Ofkeep as a pose"): where the row has no room for it, it has a line of its own under it.
    sized = lab("wait", state="actor-cast", size="1600x900", scale="1")
    there = block(sized, actors(sized)[0].get("id", 0), 138) if actors(sized) else "0,0"
    narrow = lab(f"move {there}; down; up; wait; wait", state="actor-cast", size="1600x900", scale="1")
    keep, hold = box(narrow, "keep_pose_at"), box(narrow, "clip_hold_at")
    check("on a narrow page it is under the Freeze frame row, clear of its Off",
          keep[2] > keep[0] and (keep[0] >= hold[2] + 40 or keep[1] >= hold[3]))
    opened = lab(f"move {first}; down; up; wait; move {middle_of(box(picked, 'keep_pose_at'))}; down; up; wait", state="actor-cast")
    check("the Actor page's Keep as a pose opens it for the picked performance", opened.get("keep_pose_open") is True)

    shelf = lab("wait", state="browser-poses")
    row = box(shelf, "first_pose_at")
    high = row[3] - row[1]
    put = lab(f"move {middle_of(row)}; down; up; wait", state="browser-poses")
    his = actors(put)[0].get("clips", []) if actors(put) else []
    check("a click on a pose puts it on the actor at the playhead, held",
          len(his) == 3 and his[1].get("start") == 240 and his[1].get("hold") is True and his[1].get("in") == 30
          and his[1].get("label", "").endswith("A_3P_Crouch_Idle_01"))
    check("in one undo step", put.get("undo") == "Put pose")
    door = f"{(row[0] + row[2]) / 2 - 40:.0f},{row[1] + high * 2.5:.0f}"
    absent = lab(f"move {door}; down; up; wait", state="browser-poses")
    check("a pose whose clip the level has not loaded puts nothing, and says why",
          len(actors(absent)[0].get("clips", [])) == 2 and "Not in the level's memory now" in absent.get("said", ""))
    remove = f"{row[2] - 18:.0f},{row[1] + high * 1.5:.0f}"
    removed = lab(f"move {remove}; wait; down; up; wait", state="browser-poses")
    check("its x takes a pose off the shelf",
          [p.get("name") for p in (removed.get("shelf") or {}).get("poses", [])] == ["Kneel and watch", "Door half open"])

    # "browser-poses" has three poses on the shelf: his menu, opened by a right click on him, lists them.
    menu = lab(f"move {on_him(cast)}; wait; rdown; rup; wait; wait", state="browser-poses")
    pose_row = middle_of(named(menu, "menu:pose"))
    poses_open = lab(f"move {on_him(cast)}; wait; rdown; rup; wait; wait; move {pose_row}; wait; wait", state="browser-poses")
    braced = named(poses_open, "pose:1")
    check("his menu's Put a pose lists the shelf's poses", braced[2] > braced[0] and named(poses_open, "pose:2")[2] > 0)
    on = lab(f"move {on_him(cast)}; wait; rdown; rup; wait; wait; move {pose_row}; wait; wait; "
             f"move {braced[0] + 20:.0f},{(braced[1] + braced[3]) / 2:.0f}; down; up; wait", state="browser-poses")
    clips = actors(on)[0].get("clips", []) if actors(on) else []
    check("and one chosen there is put on him, held",
          len(clips) == 3 and clips[1].get("label") == "AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Front_01"
          and clips[1].get("hold") is True and clips[1].get("in") == 45)


VAULT_HIGH_PATH = "Animations/Glacier/Assets/3P/Traversal/Vault/A_3P_Vault_High_01"


def test_favourite_and_recent_clips() -> None:
    hovered = lab(f"move {VAULT_HIGH}; wait; wait", state="browser-actor")
    star = named(hovered, "star")
    check("a clip's row has its star under the pointer", star[2] > star[0])
    # Regression (2026-12-09): the row under the star took its click (chose the clip), and the star
    # never lit. The row is drawn as one a button may overlap (anim_browser.cpp kOverlapped).
    starred = lab(f"move {VAULT_HIGH}; wait; move {middle_of(star)}; down; up; wait", state="browser-actor")
    check("a click on the star keeps the clip under Favourites", (starred.get("shelf") or {}).get("favourites") == [VAULT_HIGH_PATH])
    check("without choosing it or putting it anywhere", his_clips(starred) == [])
    twice = lab(f"move {VAULT_HIGH}; wait; move {middle_of(star)}; down; up; wait; down; up; wait", state="browser-actor")
    check("a second click takes its star away", (twice.get("shelf") or {}).get("favourites") == [])
    added = lab(f"move {VAULT_LOW}; down; up; wait; move {CLIP_ADD}; down; up; wait; wait", state="browser-actor")
    check("a clip put on a track is the first of Recent",
          (added.get("shelf") or {}).get("recent") == ["Animations/Glacier/Assets/3P/Traversal/Vault/A_3P_Vault_Low_01"])

    shelf = lab("wait", state="browser-shelf")
    rows = box(shelf, "shelf_at")
    check("Favourites, Recent and Poses are at the top of the folders", rows[3] - rows[1] > 60 and rows[0] < 420)
    poses = lab(f"move {(rows[0] + rows[2]) / 2:.0f},{rows[1] + (rows[3] - rows[1]) * 5 / 6:.0f}; down; up; wait; wait",
                state="browser-shelf")
    check("a click on Poses shows the poses", box(poses, "first_pose_at")[2] > 0 and box(shelf, "first_pose_at")[2] == 0)


def test_workspace_handles() -> None:
    r1 = lab("run workspace-in; wait")
    boxes = r1.get("boxes") or {}
    wi = boxes.get("workspace-in") or [0, 0, 0, 0]
    wo = boxes.get("workspace-out") or [0, 0, 0, 0]
    wb = boxes.get("workspace-bar") or [0, 0, 0, 0]
    check("workspace-in shows draggable In, Out, and bar boxes", wi[2] > 0 and wo[2] > 0 and wb[2] > 0)
    ix, iy = int(wi[0] + wi[2] / 2), int(wi[1] + wi[3] - 3)
    ox, oy = int(wo[0] + wo[2] / 2), int(wo[1] + wo[3] / 2)
    bx, by = int(wb[0] + wb[2] / 2), int(wb[1] + wb[3] / 2)

    # Clicking the playhead cap at the top of the ruler still scrubs even when parked on Workspace In.
    cap = lab(f"run workspace-in; wait; move {ix},{int(wi[1] + 5)}; down; move {ix + 80},{int(wi[1] + 5)}; up; wait")
    check("playhead cap keeps scrub priority over Workspace In", cap.get("playhead", 0) > 250 and abs((cap.get("boxes") or {}).get("workspace-in", [0])[0] - wi[0]) < 1.0)

    # Dragging the lower Workspace In bracket moves In without moving the playhead.
    r2 = lab(f"run workspace-in; wait; move {ix},{iy}; down; move {ix - 100},{iy}; up; wait")
    wi2 = (r2.get("boxes") or {}).get("workspace-in") or [0, 0, 0, 0]
    check("dragging Workspace In moves the In handle", wi2[0] < wi[0] - 80 and r2.get("playhead") == 240)

    # Dragging Workspace Out moves Out without moving the playhead.
    r3 = lab(f"run workspace-in; wait; move {ox},{oy}; down; move {ox - 150},{oy}; up; wait")
    wo3 = (r3.get("boxes") or {}).get("workspace-out") or [0, 0, 0, 0]
    check("dragging Workspace Out moves the Out handle", wo3[0] < wo[0] - 120 and r3.get("playhead") == 240)

    # Dragging the bottom workspace bar slides both In and Out together.
    r4a = lab("run workspace-in; move 1000,648; down; up; wait; run workspace-out; wait")
    b4 = r4a.get("boxes") or {}
    wi4, wo4, wb4 = b4["workspace-in"], b4["workspace-out"], b4["workspace-bar"]
    bx4, by4 = int(wb4[0] + wb4[2] / 2), int(wb4[1] + wb4[3] / 2)
    r4b = lab(f"run workspace-in; move 1000,648; down; up; wait; run workspace-out; wait; move {bx4},{by4}; down; move {bx4 + 80},{by4}; up; wait")
    b4b = r4b.get("boxes") or {}
    check("dragging the workspace bar slides In and Out together",
          b4b["workspace-in"][0] > wi4[0] + 60 and b4b["workspace-out"][0] > wo4[0] + 60)

    # Scrubbing the upper half of the ruler inside the workspace still scrubs the playhead.
    r5 = lab(f"run workspace-in; wait; move {bx},{int(wi[1] + 4)}; down; up; wait")
    check("clicking the upper ruler inside the workspace still scrubs",
          r5.get("playhead") != 240 and abs((r5.get("boxes") or {}).get("workspace-in", [0])[0] - wi[0]) < 1.0)

    r6 = lab("run workspace-in; wait; run workspace-clear; wait")
    check("workspace-clear removes the custom workspace bar", "workspace-bar" not in (r6.get("boxes") or {}))


def main() -> int:
    if not os.path.exists(LAB):
        print("SKIP editor_pointer_tests: the UI lab is not built (bf6 build, or scripts/build.ps1 -Target ui)")
        return 0
    if stale():
        print("SKIP editor_pointer_tests: the UI lab is older than its sources (scripts/build.ps1 -Target ui)")
        return 0
    tests = [test_the_key_list, test_the_timeline, test_the_ease, test_the_editor_size, test_path_overlay_settings, test_pause,
             test_placing_a_new_actor, test_giving_a_new_actor_up, test_the_catalogs_eye,
             test_selecting_while_the_game_is_busy, test_the_catalogs_cards, test_removing_the_levels_soldiers,
             test_the_animation_browser, test_a_performances_timing, test_removing_an_actor_by_its_action,
             test_the_walk_tool, test_gait_keys, test_gait_keys_on_the_timeline, test_track_visibility, test_shared_actor_dropdown,
             test_recording_an_actors_take, test_folding_perform, test_the_panels_edges,
             test_a_camera_that_works_with_an_actor, test_an_actors_menu, test_duplicating_an_actor,
             test_copying_performances, test_moving_an_actor_in_time, test_recasting_an_actor, test_an_actors_weapon, test_poses,
             test_favourite_and_recent_clips, test_vehicles_and_walks, test_turning_a_vehicle,
             test_dragging_a_vehicle, test_the_vehicle_pickers_list, test_vehicles_give_way, test_drawing_a_drive,
             test_drawing_a_flight, test_a_vehicle_on_its_drive, test_a_vehicles_explosions, test_drive_lanes, test_a_drive_running_into_something,
             test_the_drive_tool_gives_way, test_workspace_handles]
    # The longest go first (drawing a drive runs the lab 24 times, the walk tool 21, the key list and the
    # timeline 13).
    first = [test_drawing_a_drive, test_the_walk_tool, test_gait_keys, test_drive_lanes, test_the_key_list, test_the_timeline]
    order = first + [test for test in tests if test not in first]

    def run(test) -> list[str]:
        # A test that raises is a failure: what it said before, and how it fell, are printed at its turn.
        global failures
        _test.lines = []
        try:
            test()
        except Exception:
            with _counting:
                failures += 1
            _test.lines.append(f"FAIL {test.__name__} raised\n{traceback.format_exc().rstrip()}")
        return _test.lines

    try:
        workers = max(1, int(os.environ.get("BF6_TEST_JOBS", "3")))
    except ValueError:
        workers = 3
    with ThreadPoolExecutor(max_workers=workers) as pool:
        running = {test: pool.submit(run, test) for test in order}
        for test in tests:
            for line in running[test].result():
                print(line)
    print(f"{'PASS' if failures == 0 else 'FAIL'} editor_pointer_tests ({checks} checks, {failures} failed)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
