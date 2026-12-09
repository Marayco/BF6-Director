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
    check("and leaves the playhead where it was", one.get("playhead") == 240)
    check("and changes nothing in the film", one.get("keys") == [0, 150, 330, 540])

    twice = lab(f"move {row(2)}; down; up; down; up")
    check("a double click on a key goes to it", twice.get("playhead") == 330)

    more = lab(f"move {row(1)}; down; up; ctrl on; move {row(3)}; down; up; ctrl off")
    check("Ctrl+click adds a key to the picked ones", more.get("picked") == [150, 540])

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
    one = lab(f"move {at(330)}; down; up")
    check("a click on a key of the track picks it", one.get("picked") == [330])
    check("and leaves the playhead where it was", one.get("playhead") == 240)

    # A key is caught a few pixels to either side of it, which is a frame or two away.
    beside = lab(f"move {at(152)}; down; up")
    check("a click beside a key picks it", beside.get("picked") == [150])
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


def test_pause() -> None:
    # Regression (2026-12-08): N froze the world and held the film with it.
    going = lab("run pause")
    check("N plays the film and leaves the world running", going.get("playing") is True and going.get("frozen") is False)
    paused = lab("run pause; run pause")
    check("N again pauses it, the world still running", paused.get("playing") is False and paused.get("frozen") is False)
    again = lab("run pause; run pause; run pause")
    check("and a third time plays it on", again.get("playing") is True and again.get("frozen") is False)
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

    clicked = lab(f"move {middle_of(button)}; down; up; wait", state="actor-mark")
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


def main() -> int:
    if not os.path.exists(LAB):
        print("SKIP editor_pointer_tests: the UI lab is not built (bf6 build, or scripts/build.ps1 -Target ui)")
        return 0
    if stale():
        print("SKIP editor_pointer_tests: the UI lab is older than its sources (scripts/build.ps1 -Target ui)")
        return 0
    tests = [test_the_key_list, test_the_timeline, test_the_ease, test_the_editor_size, test_pause,
             test_placing_a_new_actor, test_giving_a_new_actor_up, test_the_catalogs_eye,
             test_selecting_while_the_game_is_busy, test_the_catalogs_cards, test_removing_the_levels_soldiers,
             test_the_animation_browser, test_a_performances_timing, test_removing_an_actor_by_its_action,
             test_the_walk_tool, test_recording_an_actors_take, test_folding_perform, test_the_panels_edges,
             test_a_camera_that_works_with_an_actor]
    # The longest go first (the walk tool runs the lab 21 times, the key list and the timeline 13).
    first = [test_the_walk_tool, test_the_key_list, test_the_timeline]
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
