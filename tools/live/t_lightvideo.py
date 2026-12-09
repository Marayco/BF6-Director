"""Live check (2026-12-09): a video exported across a light key shows the lights as the film has them at
each frame. The near lamps are keyed off at frame KEY; the film is exported as PNG frames from IN to OUT; the
frames' brightness must fall at the key and no earlier. Needs PIL and numpy.

t_lightvideo.py <pid> [lamps]
Adds two camera keys at the camera's place when the film has none (taken away again), and its own lights
(removed at the end). The frames go to the scratch folder given by %TEMP%."""
import os, sys, tempfile, time

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bf6live import Plugin  # noqa: E402

PID = int(sys.argv[1])
COUNT = int(sys.argv[2]) if len(sys.argv) > 2 else 8
IN, KEY, OUT, FPS = 30, 60, 90, 30
p = Plugin(PID)
fails = []


def check(name, ok, detail=""):
    print(("PASS " if ok else "FAIL ") + name + (f"  [{detail}]" if detail else ""))
    if not ok:
        fails.append(name)


film = p.command("film state")
own_keys = list(film["keys"])
added_keys = []
if not own_keys:
    for frame in (0, 120):
        p.command(f"film playhead {frame}")
        p.command("film key")
        added_keys.append(frame)
lamps = [l for l in p.command("light list 15 80")["lights"] if l["kind"] == "lamp" and l["on"]][:COUNT]
items = [p.command(f"film light add {l['entity']}")["item"] for l in lamps]
folder = os.path.join(tempfile.gettempdir(), "bf6d-lightvideo")
try:
    for item in items:
        p.command(f"film light key {item} off {KEY}")
    for name in os.listdir(folder) if os.path.isdir(folder) else []:
        os.remove(os.path.join(folder, name))
    p.command(f"video export range=custom in={IN} out={OUT} fps={FPS} height=360 format=png interface=hide {folder}")
    began = time.time()
    while time.time() - began < 120:
        state = p.command("video state")
        if not state.get("busy"):
            break
        time.sleep(0.25)
    print("video:", {k: state.get(k) for k in ("failed", "note", "frames", "written")})
    frames = sorted(f for f in os.listdir(folder) if f.lower().endswith(".png"))
    means = [float(np.asarray(Image.open(os.path.join(folder, f)).convert("RGB"), dtype=np.float32).mean() / 255.0) for f in frames]
    print("frames", len(frames), "means", [round(m, 4) for m in means])
    expected = (OUT - IN) * FPS // 60 + 1
    check("the export wrote every frame of the range", abs(len(frames) - expected) <= 1, f"{len(frames)} of {expected}")
    at_key = (KEY - IN) * FPS // 60   # the first frame at or after the key
    before, after = means[:at_key], means[at_key:]
    if before and after:
        drop = min(before) - max(after[1:] or after)
        steps = [means[i] - means[i + 1] for i in range(len(means) - 1)]
        biggest = max(range(len(steps)), key=lambda i: steps[i])
        check("the lamps are on in every frame before the key and off from it",
              drop > 0 and biggest in (at_key - 1, at_key),
              f"darkest before {min(before):.4f}, brightest after {max(after[1:] or after):.4f}, the step between frames {biggest} and {biggest + 1}")
finally:
    for item in items:
        p.command(f"film light remove {item}")
    for frame in added_keys:
        p.command(f"film unkey {frame}")
    p.command("film playhead 0")
    time.sleep(0.5)
    back = [p.command(f"light read {l['entity']}")["on"] for l in lamps]
    check("the lamps are the level's again after the export", all(back), str(back))
print("ALL PASS" if not fails else f"{len(fails)} FAILED: {fails}")
sys.exit(1 if fails else 0)
