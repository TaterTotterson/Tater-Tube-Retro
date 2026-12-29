#!/usr/bin/env python3
"""Test the Xbox 360 release bundle with fixture upstream downloads."""
import hashlib
import importlib.util
from io import BytesIO
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("xbox360_package", ROOT / "scripts/package-xbox360.py")
PACK = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(PACK)


def zipped(files):
    data = BytesIO()
    with ZipFile(data, "w") as archive:
        for name, content in files.items():
            archive.writestr(name, content)
    return data.getvalue()


class Xbox360PackageTest(unittest.TestCase):
    def setUp(self):
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.output = Path(directory.name)
        for name in PACK.RETRO_FILES:
            path = self.output / PACK.APP / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(f"Retro {name}")
        self.tag = "v1.2.3"
        self.source_name = f"MoonX360-{self.tag}-sources.zip"
        self.binary_name = f"MoonX360-{self.tag}.zip"
        self.source = zipped({
            "MoonX360-source/version.json": '{"version":"1.2.3"}',
            "MoonX360-source/LICENSE": "GPLv3",
            "MoonX360-source/xdk/build.py": "MoonX360 source fixture",
        })
        self.launcher = b"XEX2moon-fixture"
        self.binary = zipped({
            "MoonX360/default.xex": self.launcher,
            "MoonX360/BUILD_INFO.json": json.dumps({"version": self.tag, "test_only": False}),
            "MoonX360/licenses/MoonX360-GPL-3.0.txt": "GPLv3",
            "MoonX360/THIRD_PARTY_NOTICES.md": "Notices",
            "MoonX360/Wallpapers/home-wallpaper.png": b"wallpaper fixture",
        })

    def downloads(self):
        stable = {"tag_name": self.tag, "draft": False, "prerelease": False, "assets": []}
        root = f"https://github.com/{PACK.MOON_REPO}/releases/download/{self.tag}"
        responses = {}
        for name, contents in [(self.binary_name, self.binary), (self.source_name, self.source)]:
            url = f"{root}/{name}"
            stable["assets"].append({"name": name, "browser_download_url": url, "size": len(contents),
                                     "digest": "sha256:" + hashlib.sha256(contents).hexdigest()})
            responses[url] = contents
        responses[f"https://api.github.com/repos/{PACK.MOON_REPO}/releases/latest"] = json.dumps(stable).encode()
        return responses

    def test_development_bundle_only_packages_retro(self):
        with patch.object(PACK, "upstream") as fetch:
            with ZipFile(PACK.package_release(self.output)) as archive:
                self.assertEqual(set(archive.namelist()), {f"{PACK.APP}/{path}" for path in PACK.RETRO_FILES})
            fetch.assert_not_called()

    def test_release_uses_latest_stable_launcher_and_matching_source(self):
        fixture = self.downloads()
        with patch.object(PACK, "upstream", side_effect=lambda url: BytesIO(fixture[url])):
            with ZipFile(PACK.package_release(self.output, True)) as archive:
                companion = f"{PACK.APP}/pclink/"
                self.assertEqual(archive.read(companion + "default.xex"), self.launcher)
                self.assertEqual(archive.read(companion + "THIRD_PARTY_NOTICES.md"), b"Notices")
                self.assertEqual(archive.read(companion + "licenses/MoonX360-GPL-3.0.txt"), b"GPLv3")
                self.assertEqual(archive.read(companion + "Wallpapers/home-wallpaper.png"), b"wallpaper fixture")
                self.assertEqual(archive.read("sources/" + self.source_name), self.source)
                self.assertIn(self.tag, archive.read(companion + "Retro-bundle.txt").decode())

    def test_hash_mismatch_leaves_previous_package_intact(self):
        previous = PACK.package_release(self.output)
        expected = previous.read_bytes()
        fixture = self.downloads()
        source_url = next(url for url in fixture if url.endswith(self.source_name))
        fixture[source_url] = fixture[source_url][:-1] + b"x"
        with patch.object(PACK, "upstream", side_effect=lambda url: BytesIO(fixture[url])):
            with self.assertRaisesRegex(ValueError, "SHA-256 mismatch"):
                PACK.package_release(self.output, True)
        self.assertEqual(previous.read_bytes(), expected)


if __name__ == "__main__":
    unittest.main()
