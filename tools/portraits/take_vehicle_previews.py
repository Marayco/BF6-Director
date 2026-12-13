"""Takes 240x135 studio preview thumbnails for every vehicle model in the running game.

    py -3.12 tools/portraits/take_vehicle_previews.py [--pid N] [--only Abrams,Flyer60]

Spawns one representative version of each vehicle model at an open sunny tarmac spot, frames it at
a heroic front-3/4 telephoto angle, saves a 240x135 PNG into assets/vehicle_previews/<Model>.png
(packed into the plugin and ui-lab by scripts/pack-portraits.ps1), removes the temporary vehicle,
and restores the user's exact camera, view mode, and playhead.
"""

from __future__ import annotations

import argparse
import json
import math
import os
import subprocess
import sys
import time

from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOL = os.path.join(ROOT, "build", "tool", "bf6d.exe")
OUT_W, OUT_H = 240, 135

# Approximate framing (length, width, height) in metres for each model token so small bikes/guns
# fill the frame just as crisply as Chinooks and Abrams tanks.
FRAMING = {
    "AAV7A1":     (7.9, 3.3, 3.1),
    "Abrams":     (9.8, 3.7, 2.6),
    "Bradley":    (6.6, 3.6, 3.0),
    "CV90":       (7.0, 3.2, 2.8),
    "Cheetah":    (7.7, 3.7, 3.3),
    "Gepard":     (7.7, 3.7, 3.3),
    "Leopard":    (10.0, 3.8, 2.8),
    "AH64E":      (14.5, 5.5, 4.0),
    "AH6M":       (8.2, 3.0, 2.8),
    "MH6M":       (8.2, 3.0, 2.8),
    "Eurocopter": (11.5, 4.0, 3.5),
    "MH47":       (20.0, 6.0, 5.5),
    "UH60":       (15.5, 5.5, 4.2),
    "F16":        (15.1, 10.0, 4.8),
    "JAS39":      (14.1, 8.4, 4.5),
    "Flyer60":    (5.3, 2.0, 2.0),
    "Marauder":   (6.5, 2.7, 2.7),
    "QuadBike":   (2.3, 1.3, 1.3),
    "TheBeast":   (5.6, 2.1, 1.9),
    "Vector":     (5.0, 2.1, 2.1),
    "BGM-71TOW":  (2.2, 1.6, 1.6),
    "GDF009":     (7.4, 3.4, 2.8),
    "M2MG":       (1.8, 1.2, 1.5),
    "RHIB":       (10.5, 3.4, 2.4),
    "Drone":      (1.1, 1.1, 0.5),
}

pid = ""


def cmd(*words) -> dict:
    args = [TOOL, "cmd"]
    if pid:
        args += ["--pid", pid]
    args += [str(w) for w in words]
    done = subprocess.run(args, capture_output=True, text=True)
    lines = done.stdout.strip().splitlines()
    try:
        return json.loads(lines[-1])
    except (IndexError, ValueError):
        return {"ok": False, "error": done.stdout.strip() or done.stderr.strip()}


def pick_representative(kinds: list[dict]) -> dict[str, dict]:
    by_model: dict[str, list[dict]] = {}
    for k in kinds:
        stem = k["path"].rsplit("/", 1)[-1]
        parts = stem.split("_")
        if len(parts) < 2 or parts[0] != "Vehicle":
            continue
        model = parts[1]
        by_model.setdefault(model, []).append(k)
    chosen: dict[str, dict] = {}
    for model, opts in sorted(by_model.items()):
        non_wreck = [o for o in opts if "wreck" not in o.get("version", "").lower()]
        pool = non_wreck or opts
        pool.sort(key=lambda o: (
            0 if o.get("version") == "Standard" else
            1 if o.get("version") == "Team" else
            2 if "Player" in o.get("version", "") else 3,
            o.get("version", ""),
        ))
        chosen[model] = pool[0]
    return chosen


def wait_vehicle(item: int, timeout: float = 8.0) -> dict | None:
    until = time.time() + timeout
    while time.time() < until:
        r = cmd("film", "vehicle", "list")
        for v in r.get("vehicles") or []:
            if v.get("item") == item and v.get("made") and v.get("placed"):
                return v
        time.sleep(0.15)
    r = cmd("film", "vehicle", "list")
    for v in r.get("vehicles") or []:
        if v.get("item") == item and v.get("made"):
            return v
    return None


def wait_gone(item: int, timeout: float = 8.0) -> None:
    until = time.time() + timeout
    while time.time() < until:
        r = cmd("vehicle", "state")
        if all(h.get("item") != item for h in (r.get("held") or [])):
            return
        time.sleep(0.15)


def frame_camera(pos: tuple[float, float, float], heading_deg: float, model: str) -> None:
    length, width, height = FRAMING.get(model, (6.0, 3.0, 2.5))
    radius = math.hypot(length * 0.52, width * 0.52)
    fov_deg = 32.0
    aspect = 16.0 / 9.0
    fov_v = math.radians(fov_deg)
    fov_h = 2.0 * math.atan(math.tan(fov_v * 0.5) * aspect)
    dist_h = (radius * 1.25) / math.tan(fov_h * 0.5)
    dist_v = (max(height * 0.72, radius * 0.48)) / math.tan(fov_v * 0.5)
    dist = max(dist_h, dist_v, 2.2)

    # Front-right 3/4 view (38 degrees off nose), slightly elevated for heroic silhouette.
    h_rad = math.radians(heading_deg)
    cam_az = h_rad + math.radians(36.0)
    # Forward in BF6 is (-sin h, 0, -cos h).
    dx = -math.sin(cam_az)
    dz = -math.cos(cam_az)
    cam_x = pos[0] + dx * dist
    cam_z = pos[2] + dz * dist
    aim_y = pos[1] + height * 0.42
    cam_y = pos[1] + max(height * 0.65, dist * 0.22)

    aim_dx = pos[0] - cam_x
    aim_dy = aim_y - cam_y
    aim_dz = pos[2] - cam_z
    yaw = math.atan2(-aim_dx, -aim_dz)
    pitch = math.atan2(aim_dy, math.hypot(aim_dx, aim_dz))
    cmd("fly", "to", f"{cam_x:.4f}", f"{cam_y:.4f}", f"{cam_z:.4f}", f"{yaw:.4f}", f"{pitch:.4f}", "0")
    cmd("fly", "fov", f"{fov_deg:.2f}")


def save_thumbnail(src_path: str, dst_path: str) -> None:
    img = Image.open(src_path).convert("RGB")
    w, h = img.size
    target_aspect = OUT_W / OUT_H
    cur_aspect = w / h
    if cur_aspect > target_aspect:
        new_w = int(round(h * target_aspect))
        left = (w - new_w) // 2
        img = img.crop((left, 0, left + new_w, h))
    elif cur_aspect < target_aspect:
        new_h = int(round(w / target_aspect))
        top = (h - new_h) // 2
        img = img.crop((0, top, w, top + new_h))
    img = img.resize((OUT_W, OUT_H), Image.LANCZOS)
    img.save(dst_path)


def main() -> int:
    global pid
    ap = argparse.ArgumentParser(description="Capture 240x135 studio previews for vehicle models.")
    ap.add_argument("--pid", default="")
    ap.add_argument("--only", default="", help="comma-separated model tokens (e.g. Abrams,Flyer60)")
    ap.add_argument("--spot", nargs=3, type=float, default=[-1145.0, 199.105, 310.0])
    ap.add_argument("--heading", type=float, default=40.0)
    ap.add_argument("--out", default=os.path.join(ROOT, "assets", "vehicle_previews"))
    args = ap.parse_args()
    pid = args.pid
    os.makedirs(args.out, exist_ok=True)

    kinds_reply = cmd("vehicle", "kinds")
    if not kinds_reply.get("ok"):
        print("vehicle kinds failed:", kinds_reply)
        return 1
    reps = pick_representative(kinds_reply.get("kinds") or [])
    only = {s.strip() for s in args.only.split(",") if s.strip()} if args.only else set()
    models = [m for m in sorted(reps) if not only or m in only]

    # Save current camera, view mode, and ground height.
    fly_before = cmd("fly", "state")
    film_before = cmd("film", "state")
    g = cmd("ground", "below", f"{args.spot[0]:.4f}", f"{args.spot[1] + 2.0:.4f}", f"{args.spot[2]:.4f}")
    spot = (args.spot[0], float(g["y"]) if g.get("ok") and "y" in g else args.spot[1], args.spot[2])

    cmd("film", "view", "free")
    taken, failed = 0, []
    try:
        for idx, model in enumerate(models, 1):
            kind = reps[model]
            y_spawn = spot[1] + (1.4 if model == "Drone" else 0.0)
            t0 = time.time()
            added = cmd("film", "vehicle", "add", kind["path"],
                        f"{spot[0]:.3f}", f"{y_spawn:.3f}", f"{spot[2]:.3f}", f"{args.heading:.1f}")
            if not added.get("ok"):
                print(f"[{idx:02d}/{len(models)}] {model}: add failed ({added.get('error')})", flush=True)
                failed.append(model)
                continue
            item = int(added["item"])
            try:
                v = wait_vehicle(item, 8.0)
                if not v:
                    print(f"[{idx:02d}/{len(models)}] {model}: did not spawn", flush=True)
                    failed.append(model)
                    continue
                pos = (float(v.get("x", spot[0])), float(v.get("y", y_spawn)), float(v.get("z", spot[2])))
                # Keep helicopters/jets stationary with blades nicely framed, wait briefly for LODs/textures.
                frame_camera(pos, args.heading, model)
                time.sleep(0.55)
                shot = cmd("frame", "save", f"vprev_{model}")
                if not shot.get("ok"):
                    print(f"[{idx:02d}/{len(models)}] {model}: frame save failed ({shot.get('error')})", flush=True)
                    failed.append(model)
                else:
                    dst = os.path.join(args.out, f"{model}.png")
                    save_thumbnail(shot["path"], dst)
                    try:
                        os.remove(shot["path"])
                    except OSError:
                        pass
                    taken += 1
                    print(f"[{idx:02d}/{len(models)}] {model} ({kind['version']}): saved", flush=True)
            finally:
                # Respect the 2.0 s VehicleMayGo age floor before removing.
                rem = 2.15 - (time.time() - t0)
                if rem > 0:
                    time.sleep(rem)
                cmd("film", "vehicle", "remove", item)
                wait_gone(item, 6.0)
    finally:
        if fly_before.get("ok"):
            p = fly_before.get("position") or [0, 0, 0]
            cmd("fly", "to", f"{p[0]:.4f}", f"{p[1]:.4f}", f"{p[2]:.4f}",
                f"{fly_before.get('yaw', 0):.4f}", f"{fly_before.get('pitch', 0):.4f}",
                f"{fly_before.get('roll', 0):.4f}")
            if "fov" in fly_before:
                cmd("fly", "fov", f"{fly_before['fov']:.2f}")
        if film_before.get("ok") and film_before.get("view") in ("camera", "free"):
            cmd("film", "view", film_before["view"])

    print(f"Done: {taken}/{len(models)} vehicle previews saved to {args.out}")
    if failed:
        print("Failed:", ", ".join(failed))
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
