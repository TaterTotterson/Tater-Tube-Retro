#!/usr/bin/env python3
"""Host check for version and signed-release manifest parsing."""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]
BEARSSL = ROOT / '.cache/xbox/bearssl'
VERSION = re.search(r'project\(TaterTube VERSION ([0-9.]+)', (ROOT / 'CMakeLists.txt').read_text()).group(1)
with tempfile.TemporaryDirectory() as temporary:
    binary = Path(temporary) / 'ota-test'
    command = [
        'cc', '-std=gnu17', '-Wall', '-Wextra', '-Werror', '-DHOST',
        f'-DXBOX360_VERSION="{VERSION}"',
        '-I' + str(ROOT / 'platforms/xbox360'),
        '-I' + str(ROOT / 'platforms/xbox'),
        '-I' + str(BEARSSL / 'inc'),
        '-I' + str(BEARSSL / 'src'),
        *subprocess.check_output(['sdl2-config', '--cflags']).decode().split(),
        str(ROOT / 'platforms/xbox360/tests/ota.c'),
        str(ROOT / 'platforms/xbox360/ota.c'),
        str(BEARSSL / 'src/hash/sha2small.c'),
        str(BEARSSL / 'src/codec/dec32be.c'),
        str(BEARSSL / 'src/codec/enc32be.c'),
        '-o', str(binary),
        *subprocess.check_output(['sdl2-config', '--libs']).decode().split(),
    ]
    subprocess.run(command, check=True)
    subprocess.run([str(binary)], check=True)
