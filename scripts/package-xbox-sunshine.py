#!/usr/bin/env python3
"""Stage a built Sunshine Xbox app and the sources used to build it."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
from pathlib import Path, PurePosixPath
import re
import shutil
import subprocess
import tarfile
from tempfile import TemporaryDirectory
from urllib.parse import urlsplit

SOURCE_FILE = "Sunshine-Xbox-sources.tar.gz"
SOURCE_ORIGIN = "https://github.com/SunshineStream/Sunshine-client"
XBDK_ORIGIN = "https://github.com/XbFoundry/xbdk"
CPM_NOTICES = {
    "moonlight-common-c-src/LICENSE.txt": "Moonlight.txt",
    "moonlight-common-c-src/enet/LICENSE": "ENet.txt",
    "moonlight-common-c-src/nanors/LICENSE": "nanors.txt",
    "tomlplusplus-src/LICENSE": "tomlplusplus.txt",
}


def revision(tree):
    return subprocess.check_output(["git", "-C", tree, "rev-parse", "HEAD"], text=True).strip()


def source_filter(entry):
    parts = PurePosixPath(entry.name).parts
    if ".git" in parts:
        return None
    if parts[0] == "xbdk" and (
        parts[1:2] == ("samples",) or parts[1:3] == ("tools", "cg")
    ):
        # Examples and separately distributed shader compiler tools are not used at runtime.
        return None
    return entry


def recipe_downloads(recipe):
    # Let Bash expand the pinned upstream recipes instead of parsing shell expressions.
    command = '''
source "$1"
for index in "${!source[@]}"; do
    printf '%s\\0%s\\0' "${source[index]}" "${sha256sums[index]}"
done
'''
    fields = subprocess.check_output(["bash", "-ec", command, "source-info", recipe],
                                     cwd=recipe.parent).decode().split("\0")
    for entry, digest in zip(fields[0::2], fields[1::2]):
        name, separator, url = entry.partition("::")
        if not separator:
            url = name
            name = PurePosixPath(urlsplit(url).path).name
        if "://" not in url:
            continue  # Local files and patches are already in the XBDK source tree.
        if (not url.startswith("https://") or not name or name in {".", ".."} or "/" in name
                or not re.fullmatch(r"[a-f0-9]{64}", digest)):
            raise ValueError(f"Unverified source declared by {recipe.parent.name}: {entry}")
        yield name, url, digest


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def fetch_source(output, url, expected, license_dir):
    output.parent.mkdir(parents=True, exist_ok=True)
    # XBDK installs copies of the license texts declared by its recipes.
    for path in license_dir.rglob("*"):
        if path.is_file() and digest(path) == expected:
            shutil.copyfile(path, output)
            return
    subprocess.run(["curl", "-fLsS", "--proto", "=https", "--proto-redir", "=https",
                    "--retry", "3", "--max-time", "90", url, "-o", output], check=True)
    if digest(output) != expected:
        raise ValueError(f"Source checksum mismatch for {output.name}")


def collect_sdk_sources(sdk, packages, licenses, destination):
    downloads = []
    for line in packages.read_text().splitlines():
        package = line.split()[0]
        recipe = sdk / "pkgbuilds" / package / "PKGBUILD"
        for name, url, digest in recipe_downloads(recipe):
            downloads.append((destination / package / name, url, digest, licenses / package))
    with ThreadPoolExecutor(max_workers=5) as executor:
        list(executor.map(lambda source: fetch_source(*source), downloads))


def stage_release(client, build, sdk, packages, licenses, output):
    executable = build / "xbe" / "default.xbe"
    with executable.open("rb") as stream:
        if stream.read(4) != b"XBEH" or not (executable.parent / "assets").is_dir():
            raise ValueError("Sunshine's build did not produce an Original Xbox app")
    client_revision = revision(client)
    sdk_revision = revision(sdk)
    dependencies = sorted((build / "_deps").glob("*-src"))
    if not dependencies:
        raise ValueError("Sunshine's build did not retain its dependency sources")
    with TemporaryDirectory(dir=output) as work:
        staging = Path(work)
        external = staging / "xbdk-package-sources"
        collect_sdk_sources(sdk, packages, licenses, external)
        build_info = staging / "Sunshine-build.txt"
        build_info.write_text(
            f"Sunshine client at {client_revision}\n"
            f"{SOURCE_ORIGIN}/tree/{client_revision}\n"
            f"XBDK at {sdk_revision}\n{XBDK_ORIGIN}/tree/{sdk_revision}\n"
            f"The Retro installer ZIP includes corresponding source in sources/{SOURCE_FILE}.\n"
            "Build the Xbox client using the instructions in Sunshine-client/README.md.\n"
            "XBDK shader compiler tools are available separately from XbFoundry.\n"
        )
        source_archive = staging / SOURCE_FILE
        with tarfile.open(source_archive, "w:gz", compresslevel=4) as archive:
            archive.add(client, arcname="Sunshine-client", filter=source_filter)
            archive.add(sdk, arcname="xbdk", filter=source_filter)
            for dependency in dependencies:
                archive.add(dependency, arcname=f"cmake-dependencies/{dependency.name}", filter=source_filter)
            if external.is_dir():
                archive.add(external, arcname=external.name)
            archive.add(packages, arcname="xbox-packages.txt")
            archive.add(build_info, arcname=build_info.name)
        app = staging / "app"
        shutil.copytree(executable.parent, app)
        shutil.copyfile(client / "LICENSE", app / "LICENSE")
        shutil.copyfile(build_info, app / build_info.name)
        shutil.copytree(licenses, app / "licenses")
        for path, name in CPM_NOTICES.items():
            shutil.copyfile(build / "_deps" / path, app / "licenses" / name)
        app.rename(output / "app")
        source_archive.rename(output / SOURCE_FILE)
    print(f"Built Sunshine for Original Xbox from {client_revision}.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("client", "build", "sdk", "packages", "licenses", "output"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    stage_release(**vars(args))


if __name__ == "__main__":
    main()
