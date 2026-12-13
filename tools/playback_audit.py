"""Capture one JSON record per timeline request in a paused, loaded Director scene.

Run with the editor idle. The tool seeks the timeline, never saves, and restores
the starting integer frame on completion. Samples are successive reads, not an
atomic snapshot. A presentation is not proof that all effects have settled.
"""
import argparse
import json
import time
from pathlib import Path


def command(pid, request):
    # The server recreates its pipe between commands. Retry connection only,
    # never replay a command after a write.
    until = time.monotonic() + 1
    while True:
        try:
            pipe = open(r"\\.\pipe\bf6director-" + str(pid), "r+b", buffering=0)
            break
        except OSError:
            if time.monotonic() >= until:
                raise
            time.sleep(.002)
    with pipe:
        pipe.write((request + "\n").encode())
        response = bytearray()
        while not response.endswith(b"\n"):
            block = pipe.read(65536)
            if not block:
                raise RuntimeError("Director disconnected during " + request)
            response.extend(block)
    value = json.loads(response)
    if not value["ok"]:
        raise RuntimeError(f"{request}: {value.get('error')}")
    return value


def sample(call, frame, stats):
    start = time.perf_counter_ns()
    call(f"film playhead {frame}")
    applied = time.perf_counter_ns()
    ui = call("ui state")
    first = ui["presents"]
    picture = None
    if stats:
        picture = call("frame stats")
    while ui["presents"] <= first:
        if time.perf_counter_ns() - start > 4_000_000_000:
            raise RuntimeError(f"no new presentation at {frame}")
        time.sleep(.003)
        ui = call("ui state")
    presented = time.perf_counter_ns()
    film = call("film state")
    if film["playhead"] != frame or film["playing"]:
        raise InterruptedError("timeline changed during sweep")
    stage = call("stage state")
    vehicles = call("vehicle state")
    return dict(frame=frame, ns=start, apply_ms=(applied-start)/1e6, present_ms=(presented-start)/1e6,
                present=ui["presents"], skipped=ui["ticks_skipped"], faults=ui["editor_faults"],
                fps_ms=ui["frame_avg_ms"], picture=picture, camera=call(f"film rig at {frame}"),
                view=call("fly state"), world=call("time state"), stage=stage,
                actors=[a for a in call("actor soldiers")["soldiers"] if a["actor"]],
                drives=call("vehicle drive state"), requested=vehicles["serial"], kept=vehicles["kept"], vehicles=vehicles["held"],
                vehicle_error=vehicles["error"], end_ns=time.perf_counter_ns())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pid", type=int)
    parser.add_argument("output", type=Path)
    parser.add_argument("--reverse", action="store_true")
    parser.add_argument("--stats", action="store_true", help="measure each rendered image (adds readback cost)")
    args = parser.parse_args()

    def call(request):
        return command(args.pid, request)

    before = call("film state")
    if before["playing"] or call("video state")["busy"] or not call("stage state")["ready"]:
        raise SystemExit("Requires a paused, ready scene without an active export")
    frames = range(before["length"])
    with args.output.open("x", encoding="utf-8", buffering=1) as output:
        for count, frame in enumerate(reversed(frames) if args.reverse else frames, 1):
            record = sample(call, frame, args.stats)
            print(json.dumps(record, separators=(",", ":"), allow_nan=False), file=output)
            if count % 100 == 0:
                print(count, "frames", flush=True)
    call(f"film playhead {before['playhead']}")


if __name__ == "__main__":
    main()
