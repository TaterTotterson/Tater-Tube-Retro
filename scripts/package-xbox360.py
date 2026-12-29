#!/usr/bin/env python3
"""Package Retro and, for releases, the official MoonX360 companion."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import stat
import struct
from tempfile import TemporaryDirectory
from urllib.request import Request, urlopen
from zipfile import BadZipFile, ZIP_DEFLATED, ZIP_STORED, ZipFile

APP = "Tater-Tube-Retro-Xbox360"
MOON_REPO = "fransley2/MoonX360"
SALVIA_REPO = "danibiker/Salvia"
MUSIC_SUFFIXES = (".mp3", ".ogg", ".flac", ".m4a", ".aac", ".wma", ".mid", ".midi", ".mod", ".xm", ".it")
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
    "licenses/Xvid.txt",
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


def asset_range(url, start, end, size, output):
    if start > end:
        return
    request = Request(url, headers={"User-Agent": APP, "Range": f"bytes={start}-{end}"})
    with urlopen(request, timeout=90) as response:
        if (response.status != 206 or response.headers.get("Content-Range") !=
                f"bytes {start}-{end}/{size}"):
            raise ValueError("Salvia release server did not honor the requested byte range")
        output.seek(start)
        remaining = end - start + 1
        while remaining:
            chunk = response.read(min(1024 * 1024, remaining))
            if not chunk:
                raise ValueError("Salvia release asset ended early")
            output.write(chunk)
            remaining -= len(chunk)


def music_entry(name):
    parts = name.lower().split("/")
    return "music" in parts[:-1] or name.lower().endswith(MUSIC_SUFFIXES)


def download_salvia_without_music(url, size, destination):
    """Fetch a ZIP by byte range while omitting compressed music data entirely."""
    if size < 22 or size > 2 * 1024 * 1024 * 1024:
        raise ValueError("Unexpected Salvia release asset size")
    with destination.open("w+b") as output:
        output.truncate(size)
        asset_range(url, size - 22, size - 1, size, output)
        output.seek(size - 22)
        signature, disk, cd_disk, disk_entries, entries, cd_size, cd_offset, comment = struct.unpack(
            "<IHHHHIIH", output.read(22))
        if (signature != 0x06054B50 or disk or cd_disk or disk_entries != entries or
                entries == 0xFFFF or cd_size == 0xFFFFFFFF or comment or
                cd_offset + cd_size != size - 22):
            raise ValueError("Salvia release ZIP has an unsupported directory")
        asset_range(url, cd_offset, cd_offset + cd_size - 1, size, output)
        with ZipFile(output) as archive:
            excluded = [entry for entry in archive.infolist() if not entry.is_dir() and
                        music_entry(entry.filename)]
        spans = []
        for entry in excluded:
            asset_range(url, entry.header_offset, entry.header_offset + 29, size, output)
            output.seek(entry.header_offset)
            header = output.read(30)
            if header[:4] != b"PK\x03\x04":
                raise ValueError("Invalid Salvia music entry header")
            name_length, extra_length = struct.unpack_from("<HH", header, 26)
            begin = entry.header_offset + 30 + name_length + extra_length
            end = begin + entry.compress_size
            if end > cd_offset or begin >= end:
                raise ValueError("Invalid Salvia music entry size")
            spans.append((begin, end))
        previous = 0
        for begin, end in sorted(spans):
            if begin < previous:
                raise ValueError("Overlapping Salvia music entries")
            asset_range(url, previous, begin - 1, size, output)
            previous = end
        asset_range(url, previous, size - 1, size, output)
    return {entry.filename for entry in excluded}


def add_salvia(package, directory):
    with upstream(f"https://api.github.com/repos/{SALVIA_REPO}/releases/latest") as response:
        release = json.load(response)
    tag = release["tag_name"]
    if release["draft"] or release["prerelease"] or not re.fullmatch(r"v\d+\.\d+\.\d+", tag):
        raise ValueError("Salvia latest release is not a stable version")
    asset = next((item for item in release["assets"] if item["name"] == "Salvia-360.zip"), None)
    url = f"https://github.com/{SALVIA_REPO}/releases/download/{tag}/Salvia-360.zip"
    if (not asset or asset.get("browser_download_url") != url or
            not re.fullmatch(r"sha256:[a-f0-9]{64}", asset.get("digest") or "")):
        raise ValueError("Salvia did not publish a verified Xbox 360 release asset")
    archive_path = directory / "Salvia-360.zip"
    omitted = download_salvia_without_music(url, asset["size"], archive_path)
    license_url = f"https://raw.githubusercontent.com/{SALVIA_REPO}/{tag}/LICENSE"
    with upstream(license_url) as response:
        license_text = response.read()
    if b"GNU AFFERO GENERAL PUBLIC LICENSE" not in license_text:
        raise ValueError("Salvia license did not match the tagged source")
    with ZipFile(archive_path) as archive:
        names = set(archive.namelist())
        cores = ("Snes9x2010", "Nestopia", "Gambatte", "vba-next", "Genesis-Plus-GX",
                 "beetle-pce-fast", "stella2014", "beetle-lynx", "beetle-ngp",
                 "beetle-wswan", "pcsxr-360", "xbox64", "fbneo")
        required = {"default.xex", "salvia.cfg", "config/snes.cfg"}
        required.update(f"cores/{core}.dll" for core in cores)
        if not names.issuperset(required):
            raise ValueError("Salvia release is missing its launcher, cores, or config")
        if archive.read("default.xex")[:4] != b"XEX2":
            raise ValueError("Salvia release launcher is not an Xbox 360 XEX")
        seen = set()
        for entry in archive.infolist():
            name = entry.filename.rstrip("/")
            parts = name.split("/")
            if (not name or name.startswith("/") or stat.S_ISLNK(entry.external_attr >> 16) or
                    any(not part or part in (".", "..") or len(part) > 42 or
                        re.search(r'[:\\<>|?*";=]', part) for part in parts) or
                    name.casefold() in seen):
                raise ValueError(f"Invalid or duplicate Salvia path {entry.filename}")
            seen.add(name.casefold())
            if entry.filename in omitted or music_entry(entry.filename):
                continue
            if entry.is_dir():
                package.writestr(f"{APP}/salvia/{name}/", b"")
                continue
            with archive.open(entry) as upstream_file, package.open(f"{APP}/salvia/{name}", "w") as dest:
                shutil.copyfileobj(upstream_file, dest)
    package.writestr(f"{APP}/salvia/LICENSE", license_text)
    package.writestr(f"{APP}/salvia/Retro-bundle.txt",
                     f"Salvia {tag}\n"
                     f"Release: https://github.com/{SALVIA_REPO}/releases/tag/{tag}\n"
                     f"Source: https://github.com/{SALVIA_REPO}/tree/{tag}\n"
                     f"Upstream ZIP SHA-256: {asset['digest'][7:]}\n"
                     "Menu music is not included in this bundle.\n")
    print(f"Included Salvia {tag} ({len(omitted)} music files omitted).")


def package_release(directory, include_moonx360=False, include_salvia=False):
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
            if include_salvia:
                add_salvia(package, Path(work))
        staging.replace(output)
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--moonx360", action="store_true", help="include the latest stable MoonX360")
    parser.add_argument("--salvia", action="store_true", help="include the latest stable Salvia")
    args = parser.parse_args()
    try:
        package_release(args.output, args.moonx360, args.salvia)
    except (BadZipFile, KeyError, OSError, ValueError) as error:
        parser.exit(1, f"Xbox 360 packaging failed: {error}\n")


if __name__ == "__main__":
    main()
