#!/usr/bin/env python3
"""Build the Switch installer ZIP with selected official RetroArch cores.

The core archives are pinned by SHA-256. A changed upstream nightly fails until
retroarch-cores.json is reviewed and updated. Releases use --pinned-core-archive.
"""

import argparse
from hashlib import sha256
from pathlib import Path
import subprocess
import sys
import re
import shutil
from urllib.request import Request, urlopen
from zipfile import ZIP_DEFLATED, ZipFile
import json


ROOT = Path(__file__).resolve().parents[1]
REPO = ROOT.parents[1]
MANIFEST = ROOT / "retroarch-cores.json"
APP = ROOT / "tater-tube-retro-switch.nro"
HOME_SUPPORT = REPO / "out/switch-home-support"
HOME_SOURCE = ROOT / "home"
ACTIVITY = ROOT / "activity/tater-activity.nsp"
BOOT_LOGO_SOURCE = ROOT / "boot-logo"
BOOT_LOGO_SUPPORT = REPO / "out/switch-boot-logo-support"


def digest(data: bytes) -> str:
    return sha256(data).hexdigest()


def file_digest(path: Path) -> str:
    checksum = sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1 << 20), b""):
            checksum.update(block)
    return checksum.hexdigest()


def core_binary(base: str, spec: dict, cache: Path) -> bytes:
    name = spec["name"] + "_libretro_libnx.nro"
    archive = cache / (name + ".zip")
    if not archive.exists():
        request = Request(base + name + ".zip", headers={"User-Agent": "Tater-Tube-Retro-Switch-Preview"})
        with urlopen(request, timeout=45) as response:
            data = response.read(64 * 1024 * 1024 + 1)
        if len(data) > 64 * 1024 * 1024:
            raise RuntimeError(f"Core archive is too large: {name}")
        if digest(data) != spec["zipSha256"]:
            raise RuntimeError(f"Upstream core changed: {name}; review its new build before packaging")
        archive.write_bytes(data)
    else:
        data = archive.read_bytes()
    if digest(data) != spec["zipSha256"]:
        raise RuntimeError(f"Cached core checksum mismatch: {name}")
    with ZipFile(archive) as package:
        if package.namelist() != [name]:
            raise RuntimeError(f"Unexpected archive contents: {name}")
        binary = package.read(name)
    if binary[0x10:0x14] != b"NRO0" or digest(binary) != spec["nroSha256"]:
        raise RuntimeError(f"NRO checksum mismatch: {name}")
    return binary


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cache", type=Path, default=REPO / "out/switch-core-cache")
    parser.add_argument("--output", type=Path, default=REPO / "out/Tater-Tube-Retro-Switch-Preview.zip")
    parser.add_argument("--tag", help="Release tag to show in package notices")
    parser.add_argument("--boot-logo-zip", type=Path,
                        help="Use the optional boot-logo release ZIP already built for this tag")
    parser.add_argument("--pinned-core-archive", action="store_true",
                        help="Use the dated, hash-pinned RetroArch archive for a reproducible release")
    args = parser.parse_args()
    if not APP.is_file():
        raise SystemExit("Build the Switch NRO first with make -C platforms/switch")
    app = APP.read_bytes()
    if app[0x10:0x14] != b"NRO0":
        raise SystemExit("The Switch app output is not an NRO")
    if not ACTIVITY.is_file() or ACTIVITY.read_bytes()[:4] != b"PFS0":
        raise SystemExit("Build the Switch activity module before packaging")
    # Rebuild the native HOME applet from the same ELF as this NRO on every
    # package run, so the two dashboards cannot silently have different code.
    subprocess.run([sys.executable, str(HOME_SOURCE / "build_support.py")], check=True)
    if (not (HOME_SUPPORT / "ulaunch/bin/uLoader/applet/main").is_file() or
            not (HOME_SUPPORT / "ulaunch/bin/uRetro/main").is_file() or
            not (HOME_SUPPORT / "ulaunch/bin/uRetro/main.npdm").is_file()):
        raise SystemExit("Switch HOME support is incomplete")
    version = re.search(r"^APP_VERSION\s*:=\s*([0-9.]+)$", (ROOT / "Makefile").read_text(), re.M)
    if not version:
        raise SystemExit("Could not read the Switch app version")
    if args.boot_logo_zip:
        prefix = "switch/tater-tube-retro/boot-logo/"
        if BOOT_LOGO_SUPPORT.exists():
            shutil.rmtree(BOOT_LOGO_SUPPORT)
        with ZipFile(args.boot_logo_zip) as logo:
            names = [name for name in logo.namelist() if name.startswith(prefix) and not name.endswith("/")]
            if not any(name.startswith(prefix + "patches/") for name in names):
                raise SystemExit("Boot logo ZIP has no firmware patches")
            for name in names:
                relative = Path(name[len(prefix):])
                if ".." in relative.parts:
                    raise SystemExit("Boot logo ZIP contains an unsafe path")
                target = BOOT_LOGO_SUPPORT / relative
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(logo.read(name))
    else:
        subprocess.run([sys.executable, str(BOOT_LOGO_SOURCE / "build.py"),
                        "--tag", "v" + version.group(1),
                        "--output", str(REPO / "out/Tater-Tube-Retro-Switch-Boot-Logo-Preview.zip"),
                        "--support-output", str(BOOT_LOGO_SUPPORT)], check=True)
    if not list((BOOT_LOGO_SUPPORT / "patches").glob("*.ips")):
        raise SystemExit("Switch boot logo support is incomplete")
    manifest = json.loads(MANIFEST.read_text())
    configured = [item["name"] for item in manifest["cores"]]
    required = set(re.findall(r'"([a-z0-9]+)_libretro_libnx\.nro"',
                              (ROOT / "source/client.cpp").read_text()))
    if len(configured) != len(set(configured)) or set(configured) != required:
        raise SystemExit("Switch core manifest must match the cores selected by Game Center: " +
                         ", ".join(sorted(required)))
    args.cache.mkdir(parents=True, exist_ok=True)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    archived_cores = {}
    if args.pinned_core_archive:
        archive = args.cache / Path(manifest["archiveUrl"]).name
        if not archive.exists():
            request = Request(manifest["archiveUrl"],
                              headers={"User-Agent": "Tater-Tube-Retro-Switch-Release"})
            temporary = archive.with_suffix(archive.suffix + ".partial")
            size = 0
            with urlopen(request, timeout=90) as response, temporary.open("wb") as output:
                while block := response.read(1 << 20):
                    size += len(block)
                    if size > 500 * 1024 * 1024:
                        raise RuntimeError("Pinned core archive is too large")
                    output.write(block)
            temporary.replace(archive)
        if file_digest(archive) != manifest["archiveSha256"]:
            raise RuntimeError("Pinned RetroArch archive checksum mismatch")
        paths = ["retroarch/cores/" + item["name"] + "_libretro_libnx.nro"
                 for item in manifest["cores"]]
        extracted = args.cache / "pinned-core-extract"
        extracted.mkdir(exist_ok=True)
        subprocess.run(["bsdtar", "-xf", str(archive), "-C", str(extracted), *paths], check=True)
        for item, path in zip(manifest["cores"], paths):
            binary = (extracted / path).read_bytes()
            if binary[0x10:0x14] != b"NRO0" or digest(binary) != item["nroSha256"]:
                raise RuntimeError("Pinned RetroArch core checksum mismatch: " + item["name"])
            archived_cores[item["name"]] = binary
    notices = ["Tater Tube Retro Switch " + (args.tag or "preview"), "", "RetroArch frontend: GPL-3.0",
               "Source: " + manifest["retroarchSource"], "",
               "Core NROs are official Libretro buildbot artifacts verified by SHA-256.",
               "No ROMs or proprietary BIOS files are included.", ""]
    sums = []
    with ZipFile(args.output, "w", compression=ZIP_DEFLATED, compresslevel=6) as output:
        output.writestr("switch/tater-tube-retro/tater-tube-retro-switch.nro", app)
        output.writestr("switch/tater-tube-retro/support-version.txt",
                        (args.tag.removeprefix("v") if args.tag else version.group(1)) + "\n")
        output.write(ACTIVITY, "switch/tater-tube-retro/activity-support/exefs.nsp")
        output.write(ROOT / "activity/README.md", "switch/tater-tube-retro/activity-support/README.md")
        for path in sorted(HOME_SUPPORT.rglob("*")):
            if path.is_file():
                output.write(path, "switch/tater-tube-retro/home-support/" + path.relative_to(HOME_SUPPORT).as_posix())
        for path in sorted(BOOT_LOGO_SUPPORT.rglob("*")):
            if path.is_file():
                output.write(path, "switch/tater-tube-retro/boot-logo/" + path.relative_to(BOOT_LOGO_SUPPORT).as_posix())
        output.write(BOOT_LOGO_SOURCE / "README.md", "THIRD_PARTY_NOTICES/SWITCH-BOOT-LOGO.txt")
        output.write(ROOT / "vendor/MINIZ-LICENSE.txt", "THIRD_PARTY_NOTICES/MINIZ-LICENSE.txt")
        output.write(HOME_SOURCE / "uLaunch.LICENSE", "THIRD_PARTY_NOTICES/uLaunch-GPL-2.0.txt")
        output.write(HOME_SOURCE / "nx-hbloader.LICENSE.md", "THIRD_PARTY_NOTICES/nx-hbloader.txt")
        output.write(HOME_SOURCE / "uLaunch-1.2.6.patch", "THIRD_PARTY_NOTICES/uLaunch-1.2.6.patch")
        output.write(HOME_SOURCE / "README.md", "THIRD_PARTY_NOTICES/SWITCH-HOME-BUILD.md")
        output.writestr("THIRD_PARTY_NOTICES/SWITCH-HOME.txt",
                        "Optional Switch HOME backend: uLaunch 1.2.6 (GPL-2.0), modified for Tater Tube Retro.\n"
                        "Upstream: https://github.com/XorTroll/uLaunch/tree/1.2.6\n"
                        "Patch and build instructions: platforms/switch/home/ in the Tater Tube Retro source tree.\n"
                        "Enable it from Retro Settings; the ZIP does not replace Switch HOME automatically.\n")
        for spec in manifest["cores"]:
            name = spec["name"] + "_libretro_libnx.nro"
            binary = archived_cores.get(spec["name"])
            if binary is None:
                binary = core_binary(manifest["artifactBase"], spec, args.cache)
            path = "retroarch/cores/" + name
            output.writestr(path, binary)
            notices.extend([name + "  " + spec["license"], "Source: " + spec["source"], ""])
            sums.append(digest(binary) + "  " + path)
            print(f"Included {name} ({len(binary)} bytes)")
        output.writestr("THIRD_PARTY_NOTICES/RETROARCH-CORES.txt", "\n".join(notices))
        output.writestr("THIRD_PARTY_NOTICES/FFMPEG.txt",
                        "FFmpeg 7.1: LGPL-2.1-or-later; the enabled nvtegra port makes this build GPL-2.0-or-later.\n"
                        "Source: https://ffmpeg.org/releases/ffmpeg-7.1.tar.xz\n"
                        "Switch patches: https://github.com/devkitPro/pacman-packages/tree/03d0d7cc1d81b1a544f00b04fc748f0b8474d107/switch/ffmpeg\n"
                        "Build instructions: platforms/switch/tools/build_ffmpeg.sh in Tater Tube Retro's source tree.\n")
        output.writestr("THIRD_PARTY_NOTICES/CORE-SHA256SUMS.txt", "\n".join(sums) + "\n")
        output.writestr("THIRD_PARTY_NOTICES/CORE-MANIFEST.json", MANIFEST.read_bytes())
    print(f"Local preview package: {args.output}")


if __name__ == "__main__":
    main()
