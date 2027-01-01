#!/usr/bin/env python3
"""Check that a Switch release ZIP matches its OTA files and has no saved credentials."""

import argparse
import json
from pathlib import Path, PurePosixPath
import re
from zipfile import ZipFile


PRIVATE_NAMES = {
    "pairing.txt", "options.txt", "install-pending.txt", "activity.log",
    "activity-running.pid", "home-launch-request.txt", "home-launch-error.txt",
    "home-launch-status.txt", "home-resume.flag", "home-enabled.flag",
    "home-owned.flag", "home-backend-running.flag",
}
SECRET_PATTERNS = (
    re.compile(rb"-----BEGIN [A-Z ]*PRIVATE KEY-----"),
    re.compile(rb"\b(?:gh[pousr]_|github_pat_)[A-Za-z0-9_]{20,}"),
    re.compile(rb"\bsk-[A-Za-z0-9_-]{20,}"),
    re.compile(rb"\bBearer [A-Za-z0-9._-]{32,}"),
)


def verify(archive: Path, nro: Path, home: Path, tag: str) -> None:
    version = tag.removeprefix("v")
    if not re.fullmatch(r"v[0-9]+\.[0-9]+\.[0-9]+", tag):
        raise ValueError("Expected a stable version tag")
    prefix = "switch/tater-tube-retro/"
    app_name = prefix + "tater-tube-retro-switch.nro"
    icon = Path(__file__).resolve().parents[1] / "icon.jpg"
    home_name = prefix + "home-support/ulaunch/bin/uRetro/main"
    activity_name = prefix + "activity-support/exefs.nsp"
    with ZipFile(archive) as package:
        names = package.namelist()
        if len(names) != len(set(names)):
            raise ValueError("Duplicate Switch ZIP entry")
        for name in names:
            path = PurePosixPath(name)
            if path.is_absolute() or ".." in path.parts or not name.startswith((prefix, "retroarch/cores/", "THIRD_PARTY_NOTICES/")):
                raise ValueError("Unexpected Switch ZIP path: " + name)
            if path.name.lower() in PRIVATE_NAMES or path.name.lower().endswith((".log", ".key")):
                raise ValueError("Runtime data or key in Switch ZIP: " + name)
            if name.startswith("atmosphere/"):
                raise ValueError("Switch system override must be opt-in")
            if name.endswith("/"):
                continue
            data = package.read(name)
            if any(pattern.search(data) for pattern in SECRET_PATTERNS):
                raise ValueError("Credential-like value in Switch ZIP: " + name)
        if package.read(app_name) != nro.read_bytes() or nro.read_bytes()[0x10:0x14] != b"NRO0":
            raise ValueError("Switch app does not match the OTA NRO")
        if icon.read_bytes() not in nro.read_bytes():
            raise ValueError("Switch NRO is missing the Retro homebrew icon")
        if version.encode() not in nro.read_bytes():
            raise ValueError("Switch app does not contain the release version")
        if package.read(home_name) != home.read_bytes() or home.read_bytes()[:4] != b"NSO0":
            raise ValueError("Switch HOME applet does not match the OTA NSO")
        if package.read(activity_name)[:4] != b"PFS0":
            raise ValueError("Switch activity module is missing")
        if package.read(prefix + "support-version.txt") != (version + "\n").encode():
            raise ValueError("Switch support version does not match the release")
        if not any(name.startswith("retroarch/cores/") and name.endswith(".nro") for name in names):
            raise ValueError("Switch ZIP has no RetroArch cores")
        logo_manifest = json.loads(package.read(prefix + "boot-logo/patch-manifest.json"))
        if logo_manifest.get("release_tag") != tag:
            raise ValueError("Switch boot logo tag does not match the release")
    print("Switch release verified: app, HOME, activity, cores, logo, and no saved credentials")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("nro", type=Path)
    parser.add_argument("home", type=Path)
    parser.add_argument("tag")
    arguments = parser.parse_args()
    verify(arguments.archive, arguments.nro, arguments.home, arguments.tag)
