#!/usr/bin/env python3
"""Check file-browser copy and delete behavior on a scratch drive."""

import ctypes
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]


class FileOpsTest(unittest.TestCase):
    def test_copy_does_not_overwrite_or_recurse_into_itself(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source = root / "Source"
            source.mkdir()
            (source / "sub").mkdir()
            (source / "sub" / "item.bin").write_bytes(b"copy me")
            destination = root / "Destination"
            destination.mkdir()
            library = root / ("file_ops.dylib" if sys.platform == "darwin" else "file_ops.so")
            subprocess.run([
                "cc", "-std=c11", "-D_POSIX_C_SOURCE=200809L", "-Wall", "-Wextra", "-Werror",
                *( ["-dynamiclib"] if sys.platform == "darwin" else ["-shared", "-fPIC"] ),
                str(ROOT / "platforms/xbox360/file_ops.c"), "-o", str(library),
            ], check=True)
            ops = ctypes.CDLL(str(library))
            ops.file_copy_into.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
            ops.file_copy_into.restype = ctypes.c_char_p
            ops.file_delete_path.argtypes = [ctypes.c_char_p]
            ops.file_delete_path.restype = ctypes.c_char_p
            copied = destination / "Source"
            self.assertIsNone(ops.file_copy_into(str(source).encode(), str(destination).encode()))
            self.assertEqual((copied / "sub" / "item.bin").read_bytes(), b"copy me")
            self.assertIsNotNone(ops.file_copy_into(str(source).encode(), str(destination).encode()))
            self.assertIsNotNone(ops.file_copy_into(str(source).encode(), str(source / "sub").encode()))
            self.assertIsNone(ops.file_delete_path(str(copied).encode()))
            self.assertFalse(copied.exists())
            self.assertIsNotNone(ops.file_delete_path(str(root).encode() + b"/"))


if __name__ == "__main__":
    unittest.main()
