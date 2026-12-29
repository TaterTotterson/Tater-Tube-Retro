#!/usr/bin/env python3
"""Check installed package metadata, server merge, and HDD/USB deduping."""

from pathlib import Path
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]


def package(root, title_id, kind, filename, name, *, data=False):
    folder = root / "Content" / "0000000000000000" / title_id / kind
    folder.mkdir(parents=True, exist_ok=True)
    header = bytearray(0x511)
    header[:4] = b"LIVE"
    struct.pack_into(">I", header, 0x344, int(kind, 16))
    struct.pack_into(">I", header, 0x360, int(title_id, 16))
    header[0x411:0x411 + len(name) * 2] = name.encode("utf-16-be")
    (folder / filename).write_bytes(header)
    if data:
        (folder / (filename + ".data")).mkdir()


with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    hdd, usb = tmp / "hdd", tmp / "usb"
    package(hdd, "4D530A87", "00007000", "315B4575", "Fable Anniversary", data=True)
    package(usb, "4D530A87", "00007000", "315B4575", "Fable Anniversary", data=True)
    package(hdd, "12345678", "00007000", "ABCDEF01", "Local GoD", data=True)
    package(hdd, "584109D8", "000D0000", "ARCADE123", "Arcade Sample")
    package(hdd, "584E07D2", "00000002", "INDIE123", "Indie Sample")
    binary = tmp / "content-library-test"
    subprocess.run([
        "cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-DHOST",
        "-I" + str(ROOT / "platforms/xbox360"),
        "-I" + str(ROOT / "platforms/xbox"),
        str(ROOT / "platforms/xbox360/content_library.c"),
        str(ROOT / "platforms/xbox360/tests/content_library.c"),
        "-o", str(binary),
    ], check=True)
    subprocess.run([str(binary), str(hdd), str(usb)], check=True)
