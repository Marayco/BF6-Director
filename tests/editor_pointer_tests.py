"""The editor's pointer work, tried on the editor itself in the UI lab.

Each check starts the lab without a window, has it do what a person does with the mouse and the
keys (its --script), and reads what the film looks like afterwards from the line the lab prints:
the playhead, the keys of the camera in use, how each is eased, and which are picked.

This proves the editor's own code paths with ImGui's real input handling. It does not prove
anything about the game: the lab stands in for it.

    py -3.12 tests/editor_pointer_tests.py

Where things are is measured off a shot of the lab at this size and scale (bf6-ui-lab --shot).
When the editor's layout changes, take a new shot and put the numbers below right; the first
checks fail clearly when they are off.
"""

from __future__ import annotations

import json
import os
import subprocess
import sys
import tempfile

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

checks = 0
failures = 0


def check(name: str, condition) -> None:
    global checks, failures
    checks += 1
    if not condition:
        failures += 1
        print(f"FAIL {name}")


def row(index: int) -> str:
    return f"{ROW_X},{ROW_Y + ROW_PITCH * index}"


def at(frame: float) -> str:
    return f"{LANE_X + LANE_FRAME * frame:.1f},{LANE_Y}"


def frame_at(x: float) -> int:
    return round((x - LANE_X) / LANE_FRAME)


def lab(script: str, state: str = "camera") -> dict:
    """Runs the lab through a script and returns what it printed."""
    with tempfile.TemporaryDirectory() as folder:
        shot = os.path.join(folder, "shot.png")
        done = subprocess.run(
            [LAB, "--size", SIZE, "--scale", SCALE, "--state", state, "--shot", shot, "--script", script],
            capture_output=True, text=True, timeout=120)
    if done.returncode != 0:
        print(f"FAIL the lab ended with {done.returncode} for: {script}\n{done.stderr.strip()}")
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
    stopped = lab("run freeze")
    check("N freezes a world that runs", stopped.get("frozen") is True and stopped.get("playing") is False)
    going = lab("run freeze; run freeze")
    check("N again lets the world run and starts the film", going.get("frozen") is False and going.get("playing") is True)
    playing = lab("run freeze", state="playing")
    check("N freezes the world under a film that plays", playing.get("frozen") is True)


def main() -> int:
    if not os.path.exists(LAB):
        print("SKIP editor_pointer_tests: the UI lab is not built (bf6 build, or scripts/build.ps1 -Target ui)")
        return 0
    if stale():
        print("SKIP editor_pointer_tests: the UI lab is older than its sources (scripts/build.ps1 -Target ui)")
        return 0
    test_the_key_list()
    test_the_timeline()
    test_the_ease()
    test_the_editor_size()
    test_pause()
    print(f"{'PASS' if failures == 0 else 'FAIL'} editor_pointer_tests ({checks} checks, {failures} failed)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
