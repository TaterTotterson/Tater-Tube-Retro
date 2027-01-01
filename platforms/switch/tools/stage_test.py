#!/usr/bin/env python3
"""Package a Switch NRO for Retro's FTP test-build updater."""

from hashlib import sha256
from pathlib import Path
import json
import os
import shutil
import subprocess


ROOT = Path(__file__).resolve().parents[1]
source = ROOT / "tater-tube-retro-switch.nro"
output = ROOT / "test-update"
target = output / "tater-tube-retro-switch-test.nro"
manifest = output / "tater-tube-retro-switch-test.json"
home_elf = ROOT / "tater-tube-retro-switch.elf"
home_target = output / "tater-tube-retro-home-test.nso"

if not source.is_file():
    raise SystemExit(f"Build the Switch NRO first: {source}")

with source.open("rb") as file:
    header = file.read(0x20)
if len(header) != 0x20 or header[0x10:0x14] != b"NRO0":
    raise SystemExit("The build output is not a Switch NRO")
if not home_elf.is_file():
    raise SystemExit(f"Build the Switch ELF first: {home_elf}")
elf2nso = shutil.which("elf2nso") or str(Path(os.environ.get("DEVKITPRO", "/opt/devkitpro")) / "tools/bin/elf2nso")
if not Path(elf2nso).is_file():
    raise SystemExit("elf2nso from devkitPro is required for the HOME test build")

output.mkdir(exist_ok=True)
shutil.copyfile(source, target)
subprocess.run([elf2nso, str(home_elf), str(home_target)], check=True)
if home_target.read_bytes()[:4] != b"NSO0":
    raise SystemExit("The HOME test output is not an NSO")
digest = sha256()
with target.open("rb") as file:
    for block in iter(lambda: file.read(1 << 20), b""):
        digest.update(block)
manifest.write_text(json.dumps({"size": target.stat().st_size,
                                "sha256": digest.hexdigest(),
                                "homeSize": home_target.stat().st_size,
                                "homeSha256": sha256(home_target.read_bytes()).hexdigest()},
                               separators=(",", ":")) + "\n")
print(f"Staged {target.name} ({target.stat().st_size} bytes)")
print(f"Staged {home_target.name} ({home_target.stat().st_size} bytes)")
print(f"Manifest: {manifest}")
