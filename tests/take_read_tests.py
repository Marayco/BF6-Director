"""Offline test for tools/research/live/take_read.py.

The plugin writes a take with core/replay_take.cpp; the research reader is a second reading of
the same format, in Python. replay_take_tests.exe writes its sample take as a file and the
reader must find in it what the C++ test put there.

    py -3.12 tests/take_read_tests.py
"""

from __future__ import annotations

import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools", "research", "live"))
import take_read  # noqa: E402

checks = 0
failures = 0


def check(name: str, condition) -> None:
    global checks, failures
    checks += 1
    if not condition:
        failures += 1
        print(f"FAIL {name}")


def main() -> int:
    writer = os.path.join(ROOT, "build", "tests", "replay_take_tests.exe")
    if not os.path.exists(writer):
        print("SKIP take_read_tests (build\\tests\\replay_take_tests.exe is not built)")
        return 0
    with tempfile.TemporaryDirectory() as folder:
        path = os.path.join(folder, "sample.bf6take")
        done = subprocess.run([writer, "--write", path], capture_output=True, text=True)
        check("the sample take is written", done.returncode == 0 and os.path.exists(path))
        if done.returncode != 0:
            print(done.stdout, done.stderr)
            return 1
        ticks = take_read.read_take(path)

        check("two ticks", len(ticks) == 2)
        if len(ticks) == 2:
            a, b = ticks
            check("the first tick's time, number and header", a.time == 3.5 and a.number == 41 and a.has_header)
            check("its five times", a.times[2] == 7.25 and a.times[0] == 0.0)
            check("its two records", len(a.records) == 2)
            if len(a.records) == 2:
                first, second = a.records
                check("an update: id, payload, no blob", first.id == 11 and first.payload == bytes(range(1, 10))
                      and first.blob == b"" and not first.torn)
                check("a made object: id, payload, blob, flags, time", second.id == 12
                      and second.payload == bytes([7, 8, 9]) and len(second.blob) == 5 and second.flags == 16
                      and second.time == 3.5)
            check("the second tick", b.time == 4.5 and b.number == 42 and len(b.records) == 2)
            if len(b.records) == 2:
                check("a torn record says so", b.records[0].torn and not b.records[0].ended
                      and b.records[0].payload == bytes(range(2, 11)))
                check("an ended record says so", b.records[1].ended and b.records[1].id == 12
                      and b.records[1].payload == b"")
        check("the base: one object alive before", ticks.base is not None and list(ticks.base) == [5])
        if ticks.base and 5 in ticks.base:
            alive = ticks.base[5]
            check("its time, flags, payload and blob", alive.time == 1.25 and alive.flags == 16
                  and alive.payload == bytes(range(1, 5)) and alive.blob == bytes(range(9, 15)))
        # Played through: id 11 is spoken of without ever being made (twice the same id, so once),
        # id 12 is made in the first tick and ends in the second, the base's object stays.
        alive, made, ended, orphans, blobless, _, by_stream = take_read.play(ticks)
        check("played through: what is alive at the end", sorted(alive) == [5, 11])
        check("played through: made, ended, orphans, without a blob", (made, ended, orphans, blobless) == (1, 1, 0, 1))
        check("played through: the stream of the one without a blob", dict(by_stream) == {0: 1})

        # A file cut short is refused, not half read.
        with open(path, "rb") as f:
            whole = f.read()
        cut = os.path.join(folder, "cut.bf6take")
        with open(cut, "wb") as f:
            f.write(whole[:-3])
        try:
            take_read.read_take(cut)
            check("a take cut short is refused", False)
        except (SystemExit, Exception):
            check("a take cut short is refused", True)

    if failures:
        print(f"FAIL take_read_tests ({failures} of {checks} checks failed)")
        return 1
    print(f"PASS take_read_tests ({checks} checks)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
