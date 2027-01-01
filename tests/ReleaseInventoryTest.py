#!/usr/bin/env python3
"""Verify the multi-device release transaction without large runner downloads."""
import copy
import importlib.util
import json
from pathlib import Path
import shutil
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


INV = load('release_inventory', ROOT / 'scripts/release-inventory.py')
FIXTURES = load('release_fixtures', ROOT / 'tests/ReleaseArtifactsTest.py')


class ReleaseInventoryTest(unittest.TestCase):
    def setUp(self):
        fixture = FIXTURES.ReleaseArtifactsTest()
        fixture.setUp()
        self.addCleanup(fixture.doCleanups)
        self.root, self.config = fixture.root, fixture.config
        self.artifacts = fixture.fixtures()
        xbox = self.artifacts / 'xbox-original'
        xbox.mkdir()
        xbox_name = f'Tater-Tube-Retro-{self.config["tag"]}-xbox'
        (xbox / (xbox_name + '.xbe')).write_bytes(b'XBEHtest-launcher')
        (xbox / (xbox_name + '.zip')).write_bytes(b'test-install-archive')
        xbox360 = self.artifacts / 'xbox360'
        xbox360.mkdir()
        (xbox360 / f'Tater-Tube-Retro-{self.config["tag"]}-xbox360.xex').write_bytes(b'XEX2test-launcher')
        (xbox360 / f'Tater-Tube-Retro-{self.config["tag"]}-xbox360-plugin.xex').write_bytes(b'XEX2test-guide')
        (xbox360 / f'Tater-Tube-Retro-{self.config["tag"]}-xbox360.zip').write_bytes(b'test-xbox360-installer')
        switch = self.artifacts / 'switch'
        switch.mkdir()
        switch_name = f'Tater-Tube-Retro-{self.config["tag"]}-switch'
        (switch / (switch_name + '.nro')).write_bytes(b'NRO0test-switch-app')
        (switch / (switch_name + '-home.nso')).write_bytes(b'NSO0test-switch-home')
        (switch / (switch_name + '.zip')).write_bytes(b'test-switch-installer')
        self.reports = self.root / 'inventories'
        self.make_reports()

    def make_reports(self):
        if self.reports.exists(): shutil.rmtree(self.reports)
        for group in self.artifacts.iterdir():
            output = self.reports / group.name; output.mkdir(parents=True)
            INV.release.write_json(output / 'inventory.json', INV.inventory(self.config, group, group.name))

    def collect(self):
        output = self.root / 'publication'
        result = INV.collect(self.config, self.reports, output)
        return output, result

    def remote(self, index, draft=True):
        assets = {name: {'id': n + 1, 'name': name, 'size': item['bytes'], 'digest': 'sha256:' + item['sha256']}
                  for n, (name, item) in enumerate(index.items())}
        return {'draft': draft, 'id': 1}, assets

    def test_all_14_handhelds_and_pi_can_publish_from_small_inventories(self):
        output, files = self.collect()
        self.assertEqual(len(self.config['handhelds']), 14)
        for target in self.config['handhelds']:
            self.assertIn(target['ota_manifest'], files)
            self.assertTrue((output / 'assets' / target['ota_manifest']).is_file())
        self.assertFalse(list((output / 'assets').glob('*.img*')))
        self.assertFalse(list((output / 'assets').glob('*.muxapp')))
        sums = (output / 'assets/SHA256SUMS.txt').read_text()
        for name, item in files.items():
            if name != 'SHA256SUMS.txt': self.assertIn(item['sha256'] + '  ' + name, sums)

    def test_steam_and_pi_have_independent_archives(self):
        output, files = self.collect()
        steam = json.loads((output / 'assets/steam-update-manifest.json').read_text())
        pi = json.loads((output / 'assets/update-manifest.json').read_text())
        archive = 'Tater-Tube-Steam-' + self.config['tag'] + '-linux-x86_64.tar.zst'
        self.assertEqual(steam['target'], 'linux-x86_64')
        self.assertEqual(steam['binary_sha256'], files[archive]['sha256'])
        self.assertEqual(steam['binary_bytes'], files[archive]['bytes'])
        self.assertTrue(steam['binary_archive'].endswith('/' + archive))
        self.assertTrue(steam['manifest_url'].endswith('/latest/download/steam-update-manifest.json'))
        self.assertTrue(pi['binary_archive'].endswith('-linux-arm64.tar.gz'))
        self.assertNotEqual(pi['binary_sha256'], steam['binary_sha256'])
        self.assertIn('Install-Tater-Tube.desktop', (output / 'release-notes.md').read_text())

    def test_release_summary_precedes_downloads_and_links_to_tagged_docs(self):
        output, _ = self.collect()
        notes = (output / 'release-notes.md').read_text()
        intro, downloads = notes.split('## Downloads', 1)
        tag = self.config['tag']
        self.assertIn(f"What's changed in Tater Tube Retro {tag}", intro)
        for line in self.config['pi_manifest']['notes']:
            self.assertIn('- ' + line, intro)
        self.assertIn(f'/blob/{tag}/CHANGELOG.md', intro)
        self.assertIn(f'/blob/{tag}/README.md', intro)
        self.assertIn('Install-Tater-Tube.desktop', downloads)

    def test_xbox_manifest_matches_the_uploaded_launcher(self):
        output, files = self.collect()
        name = f'Tater-Tube-Retro-{self.config["tag"]}-xbox'
        manifest = json.loads((output / 'assets/xbox-update-manifest.json').read_text())
        self.assertEqual(manifest, {
            'target': 'xbox-original',
            'app_version': self.config['version'],
            'binary_sha256': files[name + '.xbe']['sha256'],
            'binary_bytes': files[name + '.xbe']['bytes'],
        })
        self.assertIn(name + '.zip', (output / 'release-notes.md').read_text())

    def test_missing_xbox_installer_blocks_publication(self):
        (next((self.artifacts / 'xbox-original').glob('*.zip'))).unlink()
        self.make_reports()
        with self.assertRaisesRegex(ValueError, 'Xbox release assets'):
            self.collect()

    def test_xbox360_installer_is_listed_in_release_downloads(self):
        output, files = self.collect()
        name = f'Tater-Tube-Retro-{self.config["tag"]}-xbox360'
        self.assertIn(name + '.zip', files)
        self.assertIn(name + '.zip', (output / 'release-notes.md').read_text())
        manifest = json.loads((output / 'assets/xbox360-update-manifest.json').read_text())
        self.assertEqual(manifest, {
            'target': 'xbox360',
            'app_version': self.config['version'],
            'binary_sha256': files[name + '.xex']['sha256'],
            'binary_bytes': files[name + '.xex']['bytes'],
            'plugin_sha256': files[name + '-plugin.xex']['sha256'],
            'plugin_bytes': files[name + '-plugin.xex']['bytes'],
        })

    def test_missing_xbox360_update_binary_blocks_publication(self):
        (self.artifacts / 'xbox360' / f'Tater-Tube-Retro-{self.config["tag"]}-xbox360.xex').unlink()
        self.make_reports()
        with self.assertRaisesRegex(ValueError, 'Xbox 360 release assets'):
            self.collect()

    def test_missing_xbox360_inventory_blocks_publication(self):
        shutil.rmtree(self.reports / 'xbox360')
        with self.assertRaisesRegex(ValueError, 'Incomplete release target inventory.*xbox360'):
            self.collect()

    def test_switch_support_is_shipped_in_the_main_archive(self):
        output, files = self.collect()
        name = f'Tater-Tube-Retro-{self.config["tag"]}-switch.zip'
        self.assertIn(name, files)
        self.assertIn(name, (output / 'release-notes.md').read_text())
        self.assertFalse(any('switch-boot-logo' in asset for asset in files))
        (self.artifacts / 'switch' / name).unlink()
        self.make_reports()
        shutil.rmtree(self.root / 'publication')
        with self.assertRaisesRegex(ValueError, 'Switch release assets'):
            self.collect()

    def test_switch_manifest_matches_app_and_home_applet(self):
        output, files = self.collect()
        name = f'Tater-Tube-Retro-{self.config["tag"]}-switch'
        manifest = json.loads((output / 'assets/switch-update-manifest.json').read_text())
        self.assertEqual(manifest, {
            'target': 'switch', 'app_version': self.config['version'],
            'binary_sha256': files[name + '.nro']['sha256'],
            'binary_bytes': files[name + '.nro']['bytes'],
            'home_sha256': files[name + '-home.nso']['sha256'],
            'home_bytes': files[name + '-home.nso']['bytes'],
            'archive_sha256': files[name + '.zip']['sha256'],
            'archive_bytes': files[name + '.zip']['bytes'],
        })
        self.assertIn(name + '.zip', (output / 'release-notes.md').read_text())

    def test_missing_switch_home_applet_blocks_publication(self):
        (self.artifacts / 'switch' / f'Tater-Tube-Retro-{self.config["tag"]}-switch-home.nso').unlink()
        self.make_reports()
        with self.assertRaisesRegex(ValueError, 'Switch release assets'):
            self.collect()

    def test_missing_steam_or_wrong_architecture_blocks_publication(self):
        group = self.artifacts / 'steam-linux-x86_64'
        next(group.glob('*.tar.zst')).rename(group / 'wrong-arm64.tar.zst')
        self.make_reports()
        with self.assertRaisesRegex(ValueError, 'Steam assets'):
            self.collect()
        shutil.rmtree(self.reports / group.name)
        with self.assertRaisesRegex(ValueError, 'Incomplete release'):
            self.collect()

    def test_missing_device_build_stops_publication(self):
        shutil.rmtree(self.reports / ('handheld-' + self.config['handhelds'][0]['id']))
        with self.assertRaisesRegex(ValueError, 'Incomplete release'):
            self.collect()

    def test_wrong_model_or_modified_package_hash_stops_publication(self):
        target = self.config['handhelds'][0]
        path = self.reports / ('handheld-' + target['id']) / 'inventory.json'
        original = json.loads(path.read_text())
        for key, value in (('target', 'other-model'), ('archive_sha256', '0' * 64)):
            report = copy.deepcopy(original)
            report['documents'][target['ota_manifest']][key] = value
            INV.release.write_json(path, report)
            with self.assertRaises(ValueError): self.collect()
            shutil.rmtree(self.root / 'publication')

    def test_split_image_inventory_keeps_part_sizes_and_hashes_bound_to_downloads(self):
        group = self.artifacts / ('handheld-' + self.config['handhelds'][0]['id'])
        image = next(group.glob('*.img.gz')); image.write_bytes(bytes(range(200)))
        temporary = self.root / 'split'
        with patch.object(INV.release, 'ASSET_LIMIT', 100):
            INV.release.stage_image(image, temporary, part_bytes=71)
        image.unlink()
        for path in temporary.iterdir(): shutil.copyfile(path, group / path.name)
        self.make_reports()
        output, files = self.collect()
        self.assertIn('Do not flash individual parts', (output / 'release-notes.md').read_text())
        self.assertEqual(len([name for name in files if '.part00' in name]), 3)

    def test_corrupt_part_report_stops_publication(self):
        group = self.artifacts / ('handheld-' + self.config['handhelds'][0]['id'])
        image = next(group.glob('*.img.gz')); image.write_bytes(bytes(range(200)))
        temporary = self.root / 'split'
        with patch.object(INV.release, 'ASSET_LIMIT', 100):
            INV.release.stage_image(image, temporary, part_bytes=71)
        image.unlink()
        for path in temporary.iterdir(): shutil.copyfile(path, group / path.name)
        self.make_reports()
        path = self.reports / group.name / 'inventory.json'
        report = json.loads(path.read_text())
        description = next(v for k, v in report['documents'].items() if k.endswith('.parts.json'))
        description['parts'][0]['sha256'] = '0' * 64
        INV.release.write_json(path, report)
        with self.assertRaisesRegex(ValueError, 'split image inventory'):
            self.collect()

    def test_asset_upload_failure_never_writes_a_successful_build_inventory(self):
        group = self.artifacts / 'tarball-linux-arm64'
        with patch.object(INV, 'remote_assets', return_value=({'draft': True}, {})), \
             patch.object(INV.publisher, 'gh', side_effect=RuntimeError('Upload failed')):
            with self.assertRaisesRegex(RuntimeError, 'Upload failed'):
                INV.stage(self.config, group, group.name, self.root / 'failed-inventory')
        self.assertFalse((self.root / 'failed-inventory/inventory.json').exists())

    def test_all_uploaded_checksums_pass_before_release_and_feed_publication(self):
        output, files = self.collect(); events = []
        with patch.object(INV, 'remote_assets', return_value=self.remote(files)), \
             patch.object(INV.publisher, 'gh', side_effect=lambda *a, **k: events.append(a)), \
             patch.object(INV.publisher, 'channel_manifest', return_value=None), \
             patch.object(INV.publisher, 'update_channel', side_effect=lambda *a, **k: events.append(('feed', a[2]))), \
             patch.object(INV.publisher, 'update_legacy_pi_feed', side_effect=lambda *a: events.append(('legacy',))):
            INV.publish(self.config, output, 'commit')
        publication = next(i for i, e in enumerate(events) if e[:2] == ('release', 'edit'))
        feeds = [i for i, e in enumerate(events) if e[0] in ('feed', 'legacy')]
        self.assertEqual(len(feeds), 16)
        self.assertTrue(all(index > publication for index in feeds))

    def test_mismatched_remote_image_digest_prevents_release_and_feeds(self):
        output, files = self.collect(); metadata, actual = self.remote(files)
        image = next(name for name in actual if name.endswith('.img.gz'))
        actual[image]['digest'] = 'sha256:' + '0' * 64
        with patch.object(INV, 'remote_assets', return_value=(metadata, actual)), \
             patch.object(INV.publisher, 'gh') as command, \
             patch.object(INV.publisher, 'update_channel') as feeds:
            with self.assertRaisesRegex(ValueError, 'checksum/size mismatch'):
                INV.publish(self.config, output, 'commit')
            command.assert_not_called()
            feeds.assert_not_called()

    def test_prerelease_does_not_advance_any_stable_feed(self):
        output, files = self.collect()
        with patch.object(INV, 'remote_assets', return_value=self.remote(files)), \
             patch.object(INV.publisher, 'gh') as command, \
             patch.object(INV.publisher, 'update_channel') as feeds, \
             patch.object(INV.publisher, 'update_legacy_pi_feed') as legacy:
            INV.publish({**self.config, 'prerelease': True}, output, 'commit')
            self.assertIn('--prerelease=true', command.call_args.args)
            feeds.assert_not_called(); legacy.assert_not_called()

    def test_asset_api_pagination_keeps_more_than_100_release_files(self):
        pages = [[{'name': f'asset-{n}', 'id': n} for n in range(100)],
                 [{'name': f'asset-{n}', 'id': n} for n in range(100, 137)]]
        with patch.object(INV.publisher, 'api_optional', return_value={'id': 1}), \
             patch.object(INV.publisher, 'gh', return_value=json.dumps(pages).encode()):
            _, assets = INV.remote_assets(self.config)
        self.assertEqual(len(assets), 137)

    def test_draft_404_falls_back_to_listing_before_asset_upload(self):
        draft = {'id': 12345, 'draft': True, 'tag_name': self.config['tag']}
        commands = []
        def command(*args):
            commands.append(args)
            if args[-1].endswith('/releases?per_page=100'):
                return json.dumps([[draft]]).encode()
            if args[-1].endswith('/releases/12345/assets?per_page=100'):
                return b'[[]]'
            if args[:2] == ('release', 'upload'):
                return b''
            raise AssertionError('Unexpected release command: ' + str(args))
        with patch.object(INV.publisher, 'api_optional', return_value=None), \
             patch.object(INV.publisher, 'gh', side_effect=command):
            INV.draft(self.config)  # Reuse the draft; do not create a duplicate.
            group = self.artifacts / 'tarball-linux-arm64'
            INV.stage(self.config, group, group.name, self.root / 'staged-inventory')
        self.assertTrue((self.root / 'staged-inventory/inventory.json').is_file())
        self.assertTrue(any(args[:2] == ('release', 'upload') for args in commands))
        self.assertFalse(any(args[:2] == ('release', 'create') for args in commands))

    def test_published_version_is_rejected_before_expensive_build_jobs(self):
        with patch.object(INV.publisher, 'api_optional', return_value={'draft': False}), \
             patch.object(INV.publisher, 'gh') as command:
            with self.assertRaisesRegex(ValueError, 'already published'):
                INV.draft(self.config)
            command.assert_not_called()


if __name__ == '__main__':
    unittest.main()
