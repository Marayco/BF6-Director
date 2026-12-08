"""Offline tests for tools/portraits/cutout.py: a soldier cut out of two frames of the game.

The frames are made here: a textured ground, and the same with a figure in front of it. Nothing
of the game is needed, only numpy and Pillow, which the cut-out itself works with; without them
the tests are skipped.

    py -3.12 tests/portrait_cutout_tests.py
"""

from __future__ import annotations

import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools", "portraits"))

try:
    import numpy as np
    from PIL import Image  # noqa: F401  (the cut-out needs it)
except ImportError as missing:
    print(f"SKIP portrait_cutout_tests: {missing} (py -3.12 -m pip install numpy pillow)")
    sys.exit(0)

import cutout  # noqa: E402
import take_portraits  # noqa: E402  (only what it works out without the game)

WIDTH, HEIGHT = 640, 360
SKIN = (0.80, 0.55, 0.40)
CLOTH = (0.25, 0.35, 0.20)

checks = 0
failures = 0


def check(name: str, condition) -> None:
    global checks, failures
    checks += 1
    if not condition:
        failures += 1
        print(f"FAIL {name}")


def ground() -> "np.ndarray":
    """A frame without anybody: patches of light and dark, the same every time."""
    rng = np.random.default_rng(7)
    coarse = rng.uniform(0.15, 0.6, size=(HEIGHT // 8, WIDTH // 8, 3)).astype(np.float32)
    return np.repeat(np.repeat(coarse, 8, axis=0), 8, axis=1)


def with_figure(empty: "np.ndarray", left: int = 270, top: int = 60) -> "np.ndarray":
    """The frame with a figure in it: a head on a body 100 wide, from `top` to the frame's foot."""
    frame = empty.copy()
    ys, xs = np.mgrid[0:HEIGHT, 0:WIDTH]
    head = (xs - (left + 50)) ** 2 + (ys - (top + 30)) ** 2 <= 30 ** 2
    frame[head] = SKIN
    frame[top + 55:HEIGHT, left:left + 100] = CLOTH
    return frame


def test_the_figure_is_cut_out() -> None:
    empty = ground()
    full = with_figure(empty)
    alpha = cutout.matte(full, empty)
    check("the matte has the frame's size", alpha.shape == (HEIGHT, WIDTH))
    check("and runs from nothing to all", float(alpha.min()) >= 0.0 and float(alpha.max()) <= 1.0)
    check("his head is in it", alpha[90, 320] > 0.9)
    check("and his body", alpha[250, 320] > 0.9)
    check("the ground beside him is not", alpha[250, 150] < 0.1 and alpha[250, 500] < 0.1)
    check("nor the ground above him", alpha[20, 320] < 0.1)


def test_a_part_of_him_like_the_ground_is_kept() -> None:
    empty = ground()
    full = with_figure(empty)
    # A pouch that happens to look just like what is behind it.
    full[200:216, 310:330] = empty[200:216, 310:330]
    alpha = cutout.matte(full, empty)
    check("a patch of him that looks like the ground behind it is still him", alpha[208, 320] > 0.9)


def test_what_else_changed_is_left_out() -> None:
    empty = ground()
    full = with_figure(empty)
    # Leaves that moved between the two frames, far from him and near him.
    full[40:46, 80:86] += 0.3
    full[300:305, 560:566] += 0.3
    full[100:104, 236:240] += 0.3
    alpha = cutout.matte(full, empty)
    check("a change far from him is not him", alpha[43, 83] < 0.1 and alpha[302, 563] < 0.1)
    check("nor one a little way off his shoulder", alpha[102, 238] < 0.1)
    check("he is whole all the same", alpha[90, 320] > 0.9 and alpha[250, 320] > 0.9)


def test_a_change_close_by_is_not_joined_to_him() -> None:
    empty = ground()
    full = with_figure(empty)
    # Something else that changed, seven pixels off his side: near him, and not touching him.
    full[200:212, 255:263] += 0.3
    alpha = cutout.matte(full, empty)
    check("a change close to him that does not touch him is not him", alpha[206, 259] < 0.1)
    check("and he is whole beside it", alpha[206, 290] > 0.9)


def shimmering(frame: "np.ndarray", seed: int) -> "np.ndarray":
    """The frame with the leaves of a bush in one of their states: they shimmer by themselves,
    a third of them lit differently every time, in a world that otherwise holds still. The bush
    is beside him, up against his side, and goes on behind him."""
    out = frame.copy()
    leaves = np.random.default_rng(seed).random((25, 38)) < 0.3
    out[120:220, 178:330][np.repeat(np.repeat(leaves, 4, axis=0), 4, axis=1)] += 0.2
    return out


def test_what_shimmers_by_itself_is_left_out() -> None:
    empty = ground()
    # Two frames with him and two without, taken in turn: the leaves are in another state in each.
    with_him = [with_figure(shimmering(empty, 11)), with_figure(shimmering(empty, 12))]
    without_him = [shimmering(empty, 13), shimmering(empty, 14)]
    alpha = cutout.matte(with_him, without_him)
    check("leaves that shimmer beside him are not him", float(alpha[120:220, 178:262].mean()) < 0.02)
    check("he is whole in front of them", float(alpha[150:200, 280:330].mean()) > 0.95)
    check("and his head over them", alpha[90, 320] > 0.9)
    check("the matte has a frame's size", alpha.shape == (HEIGHT, WIDTH))


def test_an_empty_pair_is_told() -> None:
    empty = ground()
    try:
        cutout.matte(empty, empty.copy())
        check("two frames with nobody in them are refused", False)
    except ValueError as problem:
        check("two frames with nobody in them are refused", "nobody" in str(problem))


def test_the_card() -> None:
    empty = ground()
    full = with_figure(empty)
    alpha = cutout.matte(full, empty)
    picture = cutout.card(full, alpha)
    check("a card's picture has a card's size", picture.size == (160, 200) and picture.mode == "RGB")
    pixels = np.asarray(picture).astype(np.float32) / 255.0
    # The crop is a card's shape and three quarters of the frame's height: 270 high, 216 wide,
    # his head 7% of that under its top and in its middle.
    head = pixels[int(200 * (0.07 + 30 / 270)), 80]
    check("his head is in the middle, near the top", np.abs(head - np.array(SKIN)).max() < 0.06)
    check("his body under it", np.abs(pixels[150, 80] - np.array(CLOTH)).max() < 0.06)
    corners = [pixels[2, 2], pixels[2, 157], pixels[197, 2]]
    check("the ground is gone: the corners are the studio's dark wall", all(float(c.max()) < 0.2 for c in corners))
    check("which is lighter behind him than at its edge", float(pixels[6, 80].mean()) > float(pixels[2, 2].mean()))
    top_rows = np.nonzero((np.abs(pixels - np.array(SKIN)).max(axis=2) < 0.06).any(axis=1))[0]
    check("with a little room over his head", top_rows.size > 0 and 8 <= int(top_rows[0]) <= 22)

    # A figure off to one side is brought to the middle of his card.
    aside = with_figure(empty, left=420)
    moved = np.asarray(cutout.card(aside, cutout.matte(aside, empty))).astype(np.float32) / 255.0
    check("a figure off to one side is in the middle of his card too",
          np.abs(moved[int(200 * (0.07 + 30 / 270)), 80] - np.array(SKIN)).max() < 0.06)

    # What he carries on his back sticks out beside his head (a launcher's tube on an arm of its
    # own): the card is centred on him, not on the room he and it take up together.
    laden = with_figure(empty)
    laden[120:130, 370:450] = CLOTH
    laden[60:130, 440:450] = CLOTH
    carried = np.asarray(cutout.card(laden, cutout.matte(laden, empty))).astype(np.float32) / 255.0
    skin = np.nonzero(np.abs(carried - np.array(SKIN)).max(axis=2) < 0.06)
    check("a thing that sticks out beside his head does not push him out of the middle",
          skin[1].size > 0 and abs(float(skin[1].mean()) - 80.0) < 8.0)


def luma(pixel) -> float:
    return float(pixel[0] * 0.2126 + pixel[1] * 0.7152 + pixel[2] * 0.0722)


def test_a_soldier_taken_in_low_light_is_lit() -> None:
    empty = ground()
    full = with_figure(empty)
    alpha = cutout.matte(full, empty)
    bright = np.asarray(cutout.card(full, alpha)).astype(np.float32) / 255.0
    # The same soldier where the level's light leaves him dark: a third as bright (his clothes
    # 0.10 of full brightness: the Prologue's yard gave 0.06 to 0.30, 2026-12-08).
    dim = np.asarray(cutout.card(full * 0.3, alpha)).astype(np.float32) / 255.0
    head_row = int(200 * (0.07 + 30 / 270))
    body, head = dim[150, 80], dim[head_row, 80]
    check("his clothes are lifted to a middle brightness", 0.26 <= luma(body) <= 0.36)
    check("in their own colour", abs(body[0] / body[1] - CLOTH[0] / CLOTH[1]) < 0.05 and
          abs(body[2] / body[1] - CLOTH[2] / CLOTH[1]) < 0.05)
    check("his face stays lighter than his clothes", luma(head) > luma(body) + 0.05)
    check("and nothing of him burns out", float(dim.max()) < 0.98)
    check("the wall behind him is the same wall", float(np.abs(dim[2, 2] - bright[2, 2]).max()) < 0.01 and
          float(np.abs(dim[197, 2] - bright[197, 2]).max()) < 0.01)
    # One in good light is left as he is (test_the_card finds his colours as they were). And one
    # nearly black is lifted only so far: what little the frame holds of him is mostly noise.
    black = np.asarray(cutout.card(full * 0.05, alpha)).astype(np.float32) / 255.0
    check("one nearly black is lifted, and not all the way", 0.05 < luma(black[150, 80]) < 0.2)


def test_cards_are_cut_again_from_a_runs_frames() -> None:
    import tempfile

    empty = ground()
    full = with_figure(empty)

    def save(frame, path: str) -> None:
        Image.fromarray((np.clip(frame, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)).save(path)

    with tempfile.TemporaryDirectory() as folder:
        shots, out = os.path.join(folder, "shots"), os.path.join(folder, "out")
        os.makedirs(shots)
        os.makedirs(out)
        # What a run leaves of kind 7: him as the game drew him, then with and without him in turn.
        stem = os.path.join(shots, "portrait-07")
        save(full, stem + "-a.png")
        for turn in range(take_portraits.TURNS):
            save(with_figure(shimmering(empty, 20 + turn)), f"{stem}-m{turn}.png")
            save(shimmering(empty, 30 + turn), f"{stem}-b{turn}.png")
        result = take_portraits.cut_card(stem, "Some_Kit", out)
        check("a card is cut from the frames a run left", result.get("ok") is True and "why" not in result)
        made = os.path.join(out, "Some_Kit.png")
        check("and saved under the kit's name, a card's size", os.path.isfile(made) and Image.open(made).size == (160, 200))
        check("with how much of the frame he covers", 0.04 <= result.get("covered", 0) <= 0.45)
        # A kind the run left no frames of is told, and nothing is written for it.
        missing = take_portraits.cut_card(os.path.join(shots, "portrait-08"), "Other_Kit", out)
        check("a kind without frames is told of", missing.get("ok") is False and "frame" in missing.get("why", ""))
        check("and gets no card", not os.path.exists(os.path.join(out, "Other_Kit.png")))


def test_a_second_run_takes_the_same_soldiers() -> None:
    # The film's actors (the plugin's `actor list`) and the soldiers the stage made (`stage made`).
    actors = [{"item": 3, "id": "0xA0"}, {"item": 4, "id": "0xB0"}, {"item": 9, "id": "0xC0"}, {"item": 11, "id": "0xE0"}]
    made = [{"client": "0xA0", "kind": "0x10"}, {"client": "0xB0", "kind": "0x20"}, {"client": "0xD0", "kind": "0x30"},
            {"client": "0xE0", "kind": "0x20"}]
    check("an actor of the film that is of the kind already is the one to take",
          take_portraits.actor_of_kind("0x10", actors, made) == 3)
    # The last one added is the one the last run parked on the kind's own place.
    check("the last of them when there are several", take_portraits.actor_of_kind("0x20", actors, made) == 11)
    check("a soldier of the kind that no actor has is not one", take_portraits.actor_of_kind("0x30", actors, made) is None)
    check("and a kind nobody was made of has none", take_portraits.actor_of_kind("0x40", actors, made) is None)
    check("nor has a film without actors", take_portraits.actor_of_kind("0x10", [], made) is None)


if __name__ == "__main__":
    test_a_second_run_takes_the_same_soldiers()
    test_the_figure_is_cut_out()
    test_a_part_of_him_like_the_ground_is_kept()
    test_what_else_changed_is_left_out()
    test_a_change_close_by_is_not_joined_to_him()
    test_what_shimmers_by_itself_is_left_out()
    test_an_empty_pair_is_told()
    test_the_card()
    test_a_soldier_taken_in_low_light_is_lit()
    test_cards_are_cut_again_from_a_runs_frames()
    if failures:
        print(f"FAIL portrait_cutout_tests ({failures} of {checks} checks failed)")
        sys.exit(1)
    print(f"PASS portrait_cutout_tests ({checks} checks)")
