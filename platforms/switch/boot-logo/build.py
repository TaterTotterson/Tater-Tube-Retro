#!/usr/bin/env python3
"""Build an optional Atmosphere boot-logo patch ZIP for a Retro release."""

import argparse
from hashlib import sha256
import json
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory
from zipfile import ZIP_DEFLATED, ZipFile

from PIL import Image


ROOT = Path(__file__).resolve().parent
UPSTREAM = "https://github.com/friedkeenan/switch-logo-patcher.git"
SUPPORT_DIRECTORY = "switch/tater-tube-retro/boot-logo"


def checksum(data: bytes) -> str:
    return sha256(data).hexdigest()


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tag", required=True, help="Retro release tag, for example v2.2.0")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--support-output", type=Path,
                        help="Also stage files for Retro's Boot Logo setting")
    parser.add_argument("--patcher-source", type=Path,
                        help="Use an existing patcher checkout (the release job fetches latest)")
    args = parser.parse_args()
    if not re.fullmatch(r"v[0-9]+\.[0-9]+\.[0-9]+(?:-[A-Za-z0-9.-]+)?", args.tag):
        parser.error("--tag must be a version tag such as v2.2.0")
    logo = ROOT / "logo.png"
    with Image.open(logo) as image:
        if image.size != (308, 350) or image.mode != "RGBA" or not image.getbbox():
            raise SystemExit("The boot logo must be a nonempty 308x350 RGBA PNG")

    with TemporaryDirectory(prefix="tater-switch-logo-") as temporary:
        working = Path(temporary)
        upstream = args.patcher_source or working / "switch-logo-patcher"
        if args.patcher_source is None:
            subprocess.run(["git", "clone", "--depth", "1", "--quiet", UPSTREAM,
                            str(upstream)], check=True)
        source = upstream / "gen_patches.py"
        license_file = upstream / "LICENSE"
        if not source.is_file() or not license_file.is_file():
            raise SystemExit("The upstream patcher checkout is incomplete")
        commit = subprocess.check_output(["git", "-C", str(upstream), "rev-parse", "HEAD"],
                                         text=True).strip()
        patches = working / "patches"
        subprocess.run([sys.executable, str(source), str(patches), str(logo)], check=True)
        generated = sorted(patches.glob("*.ips"))
        if not generated:
            raise SystemExit("The upstream patcher generated no IPS files")
        patch_bytes = {}
        for patch in generated:
            if not re.fullmatch(r"[0-9A-F]{40}\.ips", patch.name):
                raise SystemExit("Unexpected upstream patch filename: " + patch.name)
            data = patch.read_bytes()
            if not (data.startswith(b"PATCH") and data.endswith(b"EOF")):
                raise SystemExit("Invalid IPS output: " + patch.name)
            patch_bytes[patch.name] = data

        args.output.parent.mkdir(parents=True, exist_ok=True)
        logo_bytes = logo.read_bytes()
        manifest = {
            "release_tag": args.tag,
            "logo_sha256": checksum(logo_bytes),
            "patcher_url": UPSTREAM,
            "patcher_commit": commit,
            "build_ids": [name[:-4] for name in patch_bytes],
            "patch_sha256": {name: checksum(data) for name, data in patch_bytes.items()},
        }
        support_files = {"logo.png": logo_bytes,
                         "patch-manifest.json": (json.dumps(manifest, indent=2) + "\n").encode(),
                         "switch-logo-patcher-LICENSE.txt": license_file.read_bytes()}
        support_files.update({"patches/" + name: data for name, data in patch_bytes.items()})
        if args.support_output:
            patch_dir = args.support_output / "patches"
            patch_dir.mkdir(parents=True, exist_ok=True)
            for old in patch_dir.glob("*.ips"):
                old.unlink()
            for name, data in support_files.items():
                target = args.support_output / name
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(data)
        with ZipFile(args.output, "w", ZIP_DEFLATED, compresslevel=9) as archive:
            archive.writestr("BOOT-LOGO.txt", (ROOT / "README.md").read_bytes())
            archive.writestr("THIRD_PARTY_NOTICES/switch-logo-patcher-LICENSE",
                             license_file.read_bytes())
            for name, data in support_files.items():
                archive.writestr(SUPPORT_DIRECTORY + "/" + name, data)
        print("Boot logo ZIP:", args.output)
        print("Upstream patcher:", commit)
        print("Supported build IDs:", len(patch_bytes))


if __name__ == "__main__":
    main()
