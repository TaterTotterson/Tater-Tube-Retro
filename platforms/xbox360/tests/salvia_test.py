#!/usr/bin/env python3
"""Verify versioned ROM caching and Salvia's Xbox 360 launch data."""

from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[3]
with tempfile.TemporaryDirectory() as tmp:
    binary = Path(tmp) / "check"
    subprocess.run([
        "cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-DHOST",
        '-DSALVIA_DIR="./salvia"',
        "-I" + str(root / "platforms/xbox360"),
        "-I" + str(root / "platforms/xbox"),
        str(root / "platforms/xbox360/salvia.c"),
        str(root / "platforms/xbox360/emulators.c"),
        str(root / "platforms/xbox360/tests/salvia.c"),
        "-o", str(binary),
    ], check=True)
    subprocess.run([str(binary)], cwd=tmp, check=True)
with tempfile.TemporaryDirectory() as tmp:
    binary = Path(tmp) / "check-locations"
    subprocess.run([
        "cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-DHOST",
        "-DTEST_SALVIA_LOCATIONS",
        "-I" + str(root / "platforms/xbox360"),
        "-I" + str(root / "platforms/xbox"),
        str(root / "platforms/xbox360/salvia.c"),
        str(root / "platforms/xbox360/emulators.c"),
        str(root / "platforms/xbox360/tests/salvia.c"),
        "-o", str(binary),
    ], check=True)
    subprocess.run([str(binary)], cwd=tmp, check=True)
