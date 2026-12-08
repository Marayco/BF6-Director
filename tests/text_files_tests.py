"""Offline test: no source file of the tree holds a NUL byte.

On 2026-12-06 src/ui/director_ui.cpp was committed ending in six NUL bytes, and git took it for a
binary file: its diffs went blind until the Polish Commit (3a03a32) cleaned it. This reads every
file git tracks with a text extension and fails on any NUL in it.

    py -3.12 tests/text_files_tests.py
"""

from __future__ import annotations

import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TEXT = {".c", ".cc", ".cpp", ".h", ".hpp", ".inl", ".py", ".ps1", ".psm1", ".cmd", ".bat", ".md",
        ".json", ".txt", ".rc", ".cmake", ".yml", ".yaml", ".toml", ".ini", ".gitignore"}

checks = 0
failures = 0


def check(name: str, condition) -> None:
    global checks, failures
    checks += 1
    if not condition:
        failures += 1
        print(f"FAIL {name}")


def has_nul(path: str) -> bool:
    with open(path, "rb") as f:
        return b"\0" in f.read()


def tracked_text_files() -> list[str]:
    out = subprocess.run(["git", "ls-files", "-z"], cwd=ROOT, capture_output=True, check=True).stdout
    names = [n for n in out.decode("utf-8").split("\0") if n]
    keep = []
    for name in names:
        ext = os.path.splitext(name)[1].lower() or os.path.basename(name).lower()
        if ext in TEXT and not name.startswith("third_party/"):
            keep.append(name)
    return keep


def test_a_nul_is_seen() -> None:
    with tempfile.TemporaryDirectory() as folder:
        bad = os.path.join(folder, "bad.cpp")
        with open(bad, "wb") as f:
            f.write(b"int x;\n\0\0\0\0\0\0")
        good = os.path.join(folder, "good.cpp")
        with open(good, "wb") as f:
            f.write(b"int x;\n")
        check("a file ending in NUL bytes is seen", has_nul(bad))
        check("a clean file is not", not has_nul(good))


def test_no_source_file_holds_a_nul() -> None:
    files = tracked_text_files()
    check("the tree's text files are listed", len(files) > 50)
    for name in files:
        path = os.path.join(ROOT, name)
        if os.path.exists(path):
            check(f"{name} holds no NUL byte", not has_nul(path))


if __name__ == "__main__":
    test_a_nul_is_seen()
    test_no_source_file_holds_a_nul()
    print(f"text_files_tests: {checks - failures}/{checks} checks passed")
    sys.exit(1 if failures else 0)
