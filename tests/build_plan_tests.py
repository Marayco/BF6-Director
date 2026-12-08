"""Offline test for scripts/build.ps1: no line of the build's command file may outgrow cmd.exe.

cmd.exe takes no line longer than 8,191 characters, and it does not say so: the tool is handed what
is left of the line, and the linker answers "cannot open file '||.obj'". A line that lists the
tree's files grows with the tree and with the length of the path the tree sits under, so those
lists go to the compiler and the linker in response files, and a line keeps a handful of paths
whatever the tree holds.

This reads the command file the last build wrote (build/obj/<config>/build.cmd) and measures every
line as if each path in it were as long as Windows lets a path be: a line that fits then fits
wherever the repository is checked out.

    py -3.12 tests/build_plan_tests.py
"""

from __future__ import annotations

import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LIMIT = 8191         # the longest line cmd.exe takes
LONGEST_PATH = 260   # MAX_PATH: what the compiler and the linker can open

checks = 0
failures = 0


def check(name: str, condition) -> None:
    global checks, failures
    checks += 1
    if not condition:
        failures += 1
        print(f"FAIL {name}")


def quoted(line: str) -> list[str]:
    """Every path of a line: the build script quotes each one."""
    return re.findall(r'"[^"]*"', line)


def longest_it_can_get(line: str) -> int:
    """The line's length if every path in it were as long as a path can be."""
    paths = quoted(line)
    return len(line) - sum(len(p) for p in paths) + len(paths) * (LONGEST_PATH + 2)


def last_plan() -> str | None:
    plans = glob.glob(os.path.join(ROOT, "build", "obj", "*", "build.cmd"))
    return max(plans, key=os.path.getmtime) if plans else None


def test_every_line_fits_wherever_the_tree_sits(plan: str) -> None:
    with open(plan, "r", encoding="ascii", errors="replace") as f:
        lines = [line.rstrip("\r\n") for line in f]
    check("the build has commands", len(lines) > 3)
    for number, line in enumerate(lines, 1):
        most = longest_it_can_get(line)
        fits = most < LIMIT
        check(f"line {number} ({line[:48]}...): {len(quoted(line))} paths, up to {most} characters of {LIMIT}", fits)


def test_the_lists_the_lines_name_are_there(plan: str) -> None:
    with open(plan, "r", encoding="ascii", errors="replace") as f:
        text = f.read()
    lists = re.findall(r'@"([^"]+\.rsp)"', text)
    check("the files of the tree are handed over in lists", len(lists) > 0)
    for path in sorted(set(lists)):
        there = os.path.exists(path)
        check(f"the list {os.path.basename(path)} is there", there)
        if not there:
            continue
        with open(path, "r", encoding="ascii", errors="replace") as f:
            entries = [entry.strip() for entry in f if entry.strip()]
        check(f"the list {os.path.basename(path)} names files, one a line, each in quotes",
              len(entries) > 0 and all(re.fullmatch(r'"[^"]+"', entry) for entry in entries))


if __name__ == "__main__":
    plan = last_plan()
    if not plan:
        print("SKIP build_plan_tests: nothing has been built (bf6 build, or scripts/build.ps1)")
        sys.exit(0)
    test_every_line_fits_wherever_the_tree_sits(plan)
    test_the_lists_the_lines_name_are_there(plan)
    if failures:
        print(f"FAIL build_plan_tests ({failures} of {checks} checks failed)")
        sys.exit(1)
    print(f"PASS build_plan_tests ({checks} checks)")
