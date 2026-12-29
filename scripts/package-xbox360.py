#!/usr/bin/env python3
"""Package Retro and, for releases, the official MoonX360 companion."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import stat
from tempfile import TemporaryDirectory
from urllib.request import Request, urlopen
from zipfile import BadZipFile, ZIP_DEFLATED, ZIP_STORED, ZipFile

APP = "Tater-Tube-Retro-Xbox360"
MOON_REPO = "fransley2/MoonX360"
RETRO_FILES = (
    "default.xex",
    "SETUP.md",
    "retro-presence4.xex",
    "guide-accent-white.png",
    "guide-accent-white-tall.png",
    "retro-update.xex",
    "licenses/Tater-Tube-Retro.txt",
    "licenses/xsdk.txt",
    "licenses/xsdk-third-party.md",
    "licenses/stb.txt",
    "licenses/BearSSL.txt",
    "licenses/XSharper-MIT.txt",
)


def upstream(url):
    return urlopen(Request(url, headers={"User-Agent": APP}), timeout=45)


def download_moon_asset(release, name, directory):
    assets = {asset["name"]: asset for asset in release["assets"]}
    asset = assets.get(name, {})
    url = f'https://github.com/{MOON_REPO}/releases/download/{release["tag_name"]}/{name}'
    checksum = asset.get("digest") or ""
    if asset.get("browser_download_url") != url or not re.fullmatch(r"sha256:[a-f0-9]{64}", checksum):
        raise ValueError(f"MoonX360 did not publish {name} with a SHA-256 digest")
    path = directory / name
    with upstream(url) as response, path.open("wb") as stream:
        shutil.copyfileobj(response, stream)
    with path.open("rb") as stream:
        sha256 = hashlib.file_digest(stream, "sha256").hexdigest()
    if path.stat().st_size != asset["size"] or "sha256:" + sha256 != checksum:
        raise ValueError(f"MoonX360 asset size or SHA-256 mismatch for {name}")
    return path


def add_moonx360(package, directory):
    with upstream(f"https://api.github.com/repos/{MOON_REPO}/releases/latest") as response:
        release = json.load(response)
    tag = release["tag_name"]
    if release["draft"] or release["prerelease"] or not re.fullmatch(r"v\d+\.\d+\.\d+", tag):
        raise ValueError("MoonX360 latest release is not a stable version")

    binary = download_moon_asset(release, f"MoonX360-{tag}.zip", directory)
    source = download_moon_asset(release, f"MoonX360-{tag}-sources.zip", directory)
    with ZipFile(source) as archive:
        source_info = json.loads(archive.read("MoonX360-source/version.json"))
        if source_info["version"] != tag[1:] or "MoonX360-source/LICENSE" not in archive.namelist():
            raise ValueError("MoonX360 source archive does not match the released version")

    with ZipFile(binary) as archive:
        names = set(archive.namelist())
        required = {
            "MoonX360/default.xex",
            "MoonX360/BUILD_INFO.json",
            "MoonX360/THIRD_PARTY_NOTICES.md",
            "MoonX360/licenses/MoonX360-GPL-3.0.txt",
        }
        if not names.issuperset(required):
            raise ValueError("MoonX360 release is missing its launcher, build information, or licenses")
        build_info = json.loads(archive.read("MoonX360/BUILD_INFO.json"))
        with archive.open("MoonX360/default.xex") as launcher:
            if launcher.read(4) != b"XEX2" or build_info["version"] != tag or build_info["test_only"]:
                raise ValueError("MoonX360 installer does not match the released version")

        seen = set()
        for entry in archive.infolist():
            root, _, relative = entry.filename.rstrip("/").partition("/")
            if root != "MoonX360" or stat.S_ISLNK(entry.external_attr >> 16):
                raise ValueError(f"Unexpected MoonX360 archive entry {entry.filename}")
            if entry.is_dir() and not relative:
                continue
            if (set(relative.split("/")) & {"", ".", ".."} or re.search(r"[:\\]", relative)
                    or relative.casefold() in seen):
                raise ValueError(f"Invalid or duplicate MoonX360 path {entry.filename}")
            seen.add(relative.casefold())
            if not entry.is_dir():
                with archive.open(entry) as upstream_file, package.open(f"{APP}/pclink/{relative}", "w") as dest:
                    shutil.copyfileobj(upstream_file, dest)

    package.write(source, arcname=f"sources/{source.name}", compress_type=ZIP_STORED)
    package.writestr(f"{APP}/pclink/Retro-bundle.txt",
                     f"MoonX360 {tag}\n"
                     f"See https://github.com/{MOON_REPO}/releases/tag/{tag} for the upstream release.\n"
                     f"The release ZIP includes the corresponding source at sources/{source.name}.\n")
    print(f"Included MoonX360 {tag} and its corresponding source.")


def package_release(directory, include_moonx360=False):
    output = directory / f"{APP}.zip"
    # Write next to the final ZIP so replacing it after verification is atomic.
    with TemporaryDirectory(dir=directory) as work:
        staging = Path(work) / output.name
        with ZipFile(staging, "w", compression=ZIP_DEFLATED) as package:
            for filename in RETRO_FILES:
                name = f"{APP}/{filename}"
                package.write(directory / name, arcname=name)
            if include_moonx360:
                add_moonx360(package, Path(work))
        staging.replace(output)
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--moonx360", action="store_true", help="include the latest stable MoonX360")
    args = parser.parse_args()
    try:
        package_release(args.output, args.moonx360)
    except (BadZipFile, KeyError, OSError, ValueError) as error:
        parser.exit(1, f"Xbox 360 packaging failed: {error}\n")


if __name__ == "__main__":
    main()
