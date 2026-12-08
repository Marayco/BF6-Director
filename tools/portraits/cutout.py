"""A soldier cut out of frames of the game, for his card in "Select your actor".

The frames are the same view of a world that holds still, some with him and some without. Where
they differ is him. He is put in front of a studio's dark wall, cropped to his head and chest in
a card's shape, and made a card's size (src/core/portrait.h: 160 by 200).

Frames are numpy arrays of height x width x 3 floats from 0 to 1 (red, green, blue). Needs numpy
and Pillow; nothing of the game.
"""

from __future__ import annotations

import numpy as np
from PIL import Image, ImageFilter

CARD = (160, 200)        # a card's picture, in pixels: core/portrait.h kPortraitWidth, kPortraitHeight
PLAIN = 0.05             # two frames differ plainly by this much of a channel: him, surely
FAINT = 0.02             # and by this much at least where he is hard to tell from what is behind him
TALL = 0.75              # the crop's height as a share of the frame's
HEADROOM = 0.07          # the room over his head as a share of the crop's height
MIDDLE = 0.30            # his middle brightness in the card, at least: one the level left dark is lit up to it
DEEPEST = 0.5            # the strongest lift: the power his brightness is raised to, at the least
LUMA = np.array([0.2126, 0.7152, 0.0722], np.float32)


def _grown(mask: np.ndarray, pixels: int) -> np.ndarray:
    image = Image.fromarray(mask.astype(np.uint8) * 255)
    return np.asarray(image.filter(ImageFilter.MaxFilter(pixels * 2 + 1))) > 127


def _shrunk(mask: np.ndarray, pixels: int) -> np.ndarray:
    image = Image.fromarray(mask.astype(np.uint8) * 255)
    return np.asarray(image.filter(ImageFilter.MinFilter(pixels * 2 + 1))) > 127


def _reached(seed: np.ndarray, within: np.ndarray) -> np.ndarray:
    """The part of `within` that is joined to `seed`: what touches it, and no more."""
    now = seed & within
    while True:
        more = _grown(now, 1) & within
        if (more == now).all():
            return now
        now = more


def _biggest(mask: np.ndarray) -> np.ndarray:
    """The largest joined part of a mask."""
    left = mask.copy()
    best = np.zeros_like(mask)
    while left.any() and best.sum() < left.sum():
        # Begin where the mask is densest: the largest part is found first, as a rule.
        dense = np.asarray(Image.fromarray(left.astype(np.uint8) * 255).filter(ImageFilter.GaussianBlur(24)))
        y, x = np.unravel_index(int(dense.argmax()), dense.shape)
        if not left[y, x]:
            ys, xs = np.nonzero(left)
            nearest = int(((ys - y) ** 2 + (xs - x) ** 2).argmin())
            y, x = int(ys[nearest]), int(xs[nearest])
        seed = np.zeros_like(mask)
        seed[y, x] = True
        part = _reached(seed, left)
        if part.sum() > best.sum():
            best = part
        left &= ~part
    return best


def _filled(mask: np.ndarray) -> np.ndarray:
    """A mask with the holes in it closed: all that its outside cannot reach."""
    rim = np.zeros_like(mask)
    rim[0, :] = rim[-1, :] = rim[:, 0] = rim[:, -1] = True
    return ~_reached(rim, ~mask)


def _frames(given) -> list:
    return list(given) if isinstance(given, (list, tuple)) else [given]


def matte(with_him, without_him) -> np.ndarray:
    """How much of each pixel is him: height x width floats, 0 for none of it and 1 for all.

    Each side is a frame, or several frames of the same view taken in turn. He is where every
    frame with him differs from every frame without him: leaves shimmer by themselves from one
    frame to the next, in a world that holds still too, and differ in some pairs only.

    Raises ValueError when the frames do not differ: nobody stands in them.
    """
    with_him, without_him = _frames(with_him), _frames(without_him)
    height, width = with_him[0].shape[:2]
    differs = None
    for one in with_him:
        for other in without_him:
            pair = np.abs(one - other).max(axis=2)
            differs = pair if differs is None else np.minimum(differs, pair)
    # At half the size (the larger of every two by two): as fine as a card needs, and much quicker.
    half = differs[:height // 2 * 2, :width // 2 * 2].reshape(height // 2, 2, width // 2, 2).max(axis=(1, 3))
    # Him: where the frames differ plainly, less the specks, and of that the largest joined part.
    # Leaves that moved and the like are other parts.
    plain = _grown(_shrunk(_grown(half > PLAIN, 1), 2), 1)
    if not plain.any():
        raise ValueError("nobody in the frames: they do not differ")
    body = _biggest(plain)
    # With his fainter parts, never more than a few pixels from the plain ones, small bays closed
    # and the holes filled: a pouch can look just like the ground behind it.
    whole = ((half > FAINT) & _grown(body, 2)) | body
    whole = _filled(_shrunk(_grown(whole, 2), 2))
    # Back at the frame's size, and two pixels in from his edge, where he and what is behind him
    # are mixed and would show as a rim of light.
    full = Image.fromarray(whole.astype(np.uint8) * 255).resize((width, height), Image.BILINEAR)
    full = full.filter(ImageFilter.MinFilter(5)).filter(ImageFilter.GaussianBlur(1.2))
    return np.asarray(full).astype(np.float32) / 255.0


def wall(width: int, height: int) -> np.ndarray:
    """A studio's wall: dark, and a little lighter behind the head and shoulders."""
    y, x = np.mgrid[0:height, 0:width].astype(np.float32)
    u = (x / max(1, width - 1) - 0.5) / 0.62
    v = (y / max(1, height - 1) - 0.36) / 0.72
    light = np.clip(1.0 - np.sqrt(u * u + v * v), 0.0, 1.0) ** 1.6
    dark = np.array([19, 19, 21], np.float32) / 255.0
    lit = np.array([70, 71, 76], np.float32) / 255.0
    return dark + (lit - dark) * light[..., None]


def lit(picture: np.ndarray, alpha: np.ndarray) -> np.ndarray:
    """The picture as a studio's light would show him. One the level's light left dark is lifted
    until his middle brightness is MIDDLE: each pixel's brightness raised to one power, its colour
    kept, so black stays black and nothing burns out. One nearly black is lifted only as far as
    DEEPEST takes him, and one in good light is left as he is."""
    him = alpha > 0.5
    if not him.any():
        return picture
    brightness = picture @ LUMA
    middle = float(np.median(brightness[him]))
    if not 0.0 < middle < MIDDLE:
        return picture
    power = max(DEEPEST, float(np.log(MIDDLE) / np.log(middle)))
    floor = np.maximum(brightness, 1e-4)
    return np.clip(picture * (floor ** power / floor)[..., None], 0.0, 1.0)


def cut(picture: np.ndarray, alpha: np.ndarray) -> Image.Image:
    """His head and chest, lit, in front of the wall, in a card's shape, at the frame's own scale."""
    height, width = alpha.shape
    solid = alpha > 0.5
    rows = np.nonzero(solid.any(axis=1))[0]
    if rows.size == 0:
        raise ValueError("nobody in the matte")
    crop_h = min(height, int(round(height * TALL)))
    crop_w = min(width, int(round(crop_h * CARD[0] / CARD[1])))
    top = max(0, min(height - crop_h, int(round(rows[0] - crop_h * HEADROOM))))
    # Sideways he is centred by where most of him is, in the rows the crop shows: what sticks out
    # to one side of him (a launcher on his back, an arm held out) weighs little.
    columns = np.nonzero(solid[top:top + crop_h])[1]
    middle = float(columns.mean()) + 0.5 if columns.size else width / 2
    left = int(round(max(0, min(width - crop_w, middle - crop_w / 2))))
    shown = alpha[top:top + crop_h, left:left + crop_w]
    him = shown[..., None]
    out = lit(picture[top:top + crop_h, left:left + crop_w], shown) * him + wall(crop_w, crop_h) * (1.0 - him)
    return Image.fromarray((np.clip(out, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8))


def card(picture: np.ndarray, alpha: np.ndarray) -> Image.Image:
    """A card's picture of him: `cut` at a card's size."""
    return cut(picture, alpha).resize(CARD, Image.LANCZOS)


def frame(path: str) -> np.ndarray:
    """A saved frame (the plugin's `frame save`) as this module takes frames."""
    return np.asarray(Image.open(path).convert("RGB")).astype(np.float32) / 255.0
