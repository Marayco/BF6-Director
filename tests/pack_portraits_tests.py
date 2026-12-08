"""Offline tests for scripts/pack-portraits.ps1: the catalog's pictures packed for the plugin.

PNG files are made here (standard library only), packed by the script, and the pack is read back
byte by byte as core/portrait_pack.h lays it out. When the C++ tests have been built, the pack is
also handed to portrait_pack_tests.exe, so that the script and the plugin's reader are checked
against each other and not only against this file.

    py -3.12 tests/pack_portraits_tests.py
"""

from __future__ import annotations

import os
import struct
import subprocess
import sys
import tempfile
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCRIPT = os.path.join(ROOT, "scripts", "pack-portraits.ps1")
READER = os.path.join(ROOT, "build", "tests", "portrait_pack_tests.exe")
WIDTH, HEIGHT = 160, 200

checks = 0
failures = 0


def check(name: str, condition) -> None:
    global checks, failures
    checks += 1
    if not condition:
        failures += 1
        print(f"FAIL {name}")


def write_png(path: str, width: int, height: int, pixel, alpha: bool = False) -> None:
    """An 8-bit PNG whose pixel (x, y) is pixel(x, y): (red, green, blue), with alpha a fourth."""
    rows = b"".join(b"\0" + bytes(c for x in range(width) for c in pixel(x, y)) for y in range(height))

    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))

    header = struct.pack(">IIBBBBB", width, height, 8, 6 if alpha else 2, 0, 0, 0)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def pack(source: str, out: str) -> subprocess.CompletedProcess:
    return subprocess.run(
        ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", SCRIPT, "-Source", source, "-Out", out],
        capture_output=True,
        text=True,
    )


def read_pack(path: str):
    """The pack as core/portrait_pack.h lays it out: [(name, pixels)], pixels blue, green, red."""
    with open(path, "rb") as f:
        data = f.read()
    magic, version, count, width, height = struct.unpack_from("<8sIIII", data, 0)
    pictures = []
    at = 24
    for _ in range(count):
        (length,) = struct.unpack_from("<I", data, at)
        at += 4
        name = data[at : at + length].decode("ascii")
        at += length
        pictures.append((name, data[at : at + width * height * 3]))
        at += width * height * 3
    return magic, version, width, height, pictures, len(data) - at


def gradient(x: int, y: int):
    return (x % 256, y % 256, 7)


def test_pictures_are_packed_in_name_order() -> None:
    with tempfile.TemporaryDirectory() as folder:
        # Written out of order: the pack's order is the names', whatever the folder's.
        write_png(os.path.join(folder, "PDAISC_Squad_Recon_M01.png"), WIDTH, HEIGHT, lambda x, y: (200, 100, 50))
        write_png(os.path.join(folder, "PDAISC_Enemy_Recon_SP.png"), WIDTH, HEIGHT, gradient)
        with open(os.path.join(folder, "notes.txt"), "w") as f:
            f.write("not a picture")
        out = os.path.join(folder, "gen", "portraits.bin")   # a folder that is not there yet
        done = pack(folder, out)
        check("the script succeeds", done.returncode == 0)
        if done.returncode != 0:
            print(done.stdout, done.stderr)
            return
        magic, version, width, height, pictures, left_over = read_pack(out)
        check("magic", magic == b"BF6DPORT")
        check("version 1", version == 1)
        check("a picture's size", (width, height) == (WIDTH, HEIGHT))
        check("two pictures, nothing after them", len(pictures) == 2 and left_over == 0)
        if len(pictures) != 2:
            return
        check("in the order of their names", [name for name, _ in pictures] == ["PDAISC_Enemy_Recon_SP", "PDAISC_Squad_Recon_M01"])
        first = pictures[0][1]
        check("all of a picture's pixels", len(first) == WIDTH * HEIGHT * 3)

        def at(pixels: bytes, x: int, y: int):
            return tuple(pixels[(y * WIDTH + x) * 3 : (y * WIDTH + x) * 3 + 3])

        # Blue, green, red; rows from the top.
        check("its first pixel", at(first, 0, 0) == (7, 0, 0))
        check("a pixel to the right is redder", at(first, 3, 0) == (7, 0, 3))
        check("a pixel further down is greener", at(first, 0, 5) == (7, 5, 0))
        check("its last pixel", at(first, WIDTH - 1, HEIGHT - 1) == (7, (HEIGHT - 1) % 256, (WIDTH - 1) % 256))
        check("the second picture's colour", at(pictures[1][1], 80, 100) == (50, 100, 200))

        # The plugin's own reader takes the same file and finds the same pixel.
        if os.path.exists(READER):
            read = subprocess.run([READER, "--pack", out, "PDAISC_Enemy_Recon_SP", "3", "5", "3", "5", "7"], capture_output=True, text=True)
            check("the plugin's reader finds red 3, green 5, blue 7 at (3, 5)", read.returncode == 0)
            if read.returncode != 0:
                print(read.stdout, read.stderr)
            wrong = subprocess.run([READER, "--pack", out, "PDAISC_Enemy_Recon_SP", "3", "5", "7", "5", "3"], capture_output=True, text=True)
            check("and says so when the pixel is another", wrong.returncode != 0)
        else:
            print("SKIP the plugin's reader: build/tests/portrait_pack_tests.exe is not built")


def test_a_picture_with_alpha_is_packed_without_it() -> None:
    with tempfile.TemporaryDirectory() as folder:
        write_png(os.path.join(folder, "PDAISC_Tertiary_Berkeley.png"), WIDTH, HEIGHT, lambda x, y: (10, 20, 30, 255), alpha=True)
        out = os.path.join(folder, "portraits.bin")
        done = pack(folder, out)
        check("a picture with alpha is taken", done.returncode == 0)
        if done.returncode != 0:
            print(done.stdout, done.stderr)
            return
        _, _, _, _, pictures, left_over = read_pack(out)
        check("one picture of three bytes a pixel", len(pictures) == 1 and left_over == 0 and len(pictures[0][1]) == WIDTH * HEIGHT * 3)
        if pictures:
            check("its colour", tuple(pictures[0][1][:3]) == (30, 20, 10))


def test_no_pictures_make_a_pack_of_none() -> None:
    with tempfile.TemporaryDirectory() as folder:
        out = os.path.join(folder, "portraits.bin")
        done = pack(os.path.join(folder, "missing"), out)
        check("a folder that is not there is no failure", done.returncode == 0)
        if done.returncode != 0:
            print(done.stdout, done.stderr)
            return
        magic, version, width, height, pictures, left_over = read_pack(out)
        check("a pack of none", magic == b"BF6DPORT" and version == 1 and (width, height) == (WIDTH, HEIGHT) and not pictures and left_over == 0)


def test_a_picture_of_another_size_fails_the_build() -> None:
    with tempfile.TemporaryDirectory() as folder:
        write_png(os.path.join(folder, "PDAISC_Enemy_Recon_SP.png"), WIDTH, HEIGHT, gradient)
        write_png(os.path.join(folder, "PDAISC_Too_Small.png"), 100, 100, gradient)
        out = os.path.join(folder, "portraits.bin")
        done = pack(folder, out)
        check("the script fails", done.returncode != 0)
        check("and names the picture", "PDAISC_Too_Small" in (done.stdout + done.stderr))
        check("and leaves no pack behind", not os.path.exists(out))


if __name__ == "__main__":
    test_pictures_are_packed_in_name_order()
    test_a_picture_with_alpha_is_packed_without_it()
    test_no_pictures_make_a_pack_of_none()
    test_a_picture_of_another_size_fails_the_build()
    if failures:
        print(f"FAIL pack_portraits_tests ({failures} of {checks} checks failed)")
        sys.exit(1)
    print(f"PASS pack_portraits_tests ({checks} checks)")
