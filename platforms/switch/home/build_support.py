#!/usr/bin/env python3
"""Stage the pinned uLaunch HOME support with Retro's patched uSystem backend."""

import argparse
from hashlib import sha256
import os
from pathlib import Path
import shutil
import subprocess
from urllib.request import Request, urlopen
from zipfile import ZipFile


REPO = Path(__file__).resolve().parents[3]
VERSION = "1.2.6"
URL = f"https://github.com/XorTroll/uLaunch/releases/download/{VERSION}/uLaunch.zip"
ZIP_SHA256 = "f17a3bbf2736611361cd957b2a94e8968d4035183dc7b0b57f6d5ee68fd5fb22"
BACKEND_SHA256 = "050ac3f282a2852c1016fc43506946156a57165916d4f69246e3a28ffaab8af7"


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive", type=Path, default=REPO / "out/switch-home-cache/uLaunch-1.2.6.zip")
    parser.add_argument("--backend", type=Path, default=Path(__file__).with_name("uSystem.nsp"),
                        help="uSystem.nsp built from the adjacent source patch")
    parser.add_argument("--retro-elf", type=Path,
                        default=REPO / "platforms/switch/tater-tube-retro-switch.elf",
                        help="Retro's built Switch ELF for the native HOME applet")
    parser.add_argument("--output", type=Path, default=REPO / "out/switch-home-support")
    args = parser.parse_args()

    if not args.archive.exists():
        args.archive.parent.mkdir(parents=True, exist_ok=True)
        request = Request(URL, headers={"User-Agent": "Tater-Tube-Retro-Switch-HOME"})
        with urlopen(request, timeout=60) as response:
            data = response.read(32 * 1024 * 1024 + 1)
        if len(data) > 32 * 1024 * 1024:
            raise SystemExit("uLaunch archive exceeds the expected size")
        args.archive.write_bytes(data)
    if sha256(args.archive.read_bytes()).hexdigest() != ZIP_SHA256:
        raise SystemExit("uLaunch archive checksum mismatch")

    backend = args.backend.read_bytes()
    if len(backend) < 65536 or backend[:4] != b"PFS0":
        raise SystemExit("The patched uSystem output is not a valid ExeFS NSP")
    if args.backend == Path(__file__).with_name("uSystem.nsp") and sha256(backend).hexdigest() != BACKEND_SHA256:
        raise SystemExit("Bundled Retro HOME backend checksum mismatch")
    if not args.retro_elf.is_file():
        raise SystemExit("Build the Switch app ELF before staging HOME support")
    elf2nso = shutil.which("elf2nso") or str(Path(os.environ.get("DEVKITPRO", "/opt/devkitpro")) / "tools/bin/elf2nso")
    if not Path(elf2nso).is_file():
        raise SystemExit("elf2nso from devkitPro is required for the native HOME applet")
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / "exefs.nsp").write_bytes(backend)
    with ZipFile(args.archive) as source:
        names = source.namelist()
        required = {"ulaunch/bin/uLoader/applet/main", "ulaunch/bin/uLoader/applet/main.npdm",
                    "ulaunch/bin/uMenu/main", "ulaunch/bin/uMenu/main.npdm",
                    "ulaunch/bin/uMenu/romfs.bin"}
        if not required.issubset(names):
            raise SystemExit("Pinned uLaunch package is missing required HOME components")
        for name in names:
            if not name.startswith("ulaunch/") or name.endswith("/"):
                continue
            target = args.output / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(backend if name == "ulaunch/bin/uSystem/exefs.nsp" else source.read(name))
    native = args.output / "ulaunch/bin/uRetro"
    native.mkdir(parents=True, exist_ok=True)
    subprocess.run([elf2nso, str(args.retro_elf), str(native / "main")], check=True)
    if (native / "main").read_bytes()[:4] != b"NSO0":
        raise SystemExit("Native Retro HOME executable is not a valid NSO")
    shutil.copyfile(args.output / "ulaunch/bin/uMenu/main.npdm", native / "main.npdm")
    (args.output / "native-home.sha256").write_text(sha256((native / "main").read_bytes()).hexdigest() + "\n")
    print("Staged Switch HOME support:", args.output)
    print("uLaunch release:", VERSION, ZIP_SHA256)
    print("Patched backend:", sha256(backend).hexdigest())
    print("Native Retro HOME:", sha256((native / "main").read_bytes()).hexdigest())


if __name__ == "__main__":
    main()
