#!/usr/bin/env python3
"""Exercise release gates without network access or a repository token."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import publish_compiler_release as release
import package_compiler


class PublishTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='ultima publish ')
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.artifacts = self.root / 'artifacts'
        self.artifacts.mkdir()
        self.output = self.root / 'release'
        self.repo = 'example/ultima'
        self.commit = 'a' * 40
        self.version = '0.1.0'
        self.tag = 'v' + self.version
        self.make_artifacts()

    def make_artifacts(self):
        for target in release.TARGETS:
            directory = self.artifacts / ('ultima-' + target)
            directory.mkdir()
            name = release.archive_name(self.version, target)
            (directory / name).write_bytes(target.encode())
            release.record(directory, self.version, target)

    def publish(self):
        return release.publish(self.repo, self.tag, self.commit, self.artifacts, self.output)

    def test_tag_policy_and_archive_naming(self):
        for tag in ('v0.1.0', 'v1.2.3-rc.1', 'v0.0.0-dev'):
            version = release.version_for_tag(tag)
            self.assertEqual(release.archive_name(version, package_compiler.native_target()),
                             package_compiler.archive_name(version))
        for tag in ('vscode-v0.62.0', 'bootstrap-v1', 'v01.2.3', 'v1.2', '1.2.3',
                    'v1.2.3\n', 'v1.2.3+build', 'v1.2.3/other'):
            with self.subTest(tag=tag), self.assertRaises(ValueError):
                release.version_for_tag(tag)

    def test_exact_assets_and_checksums(self):
        files = release.collect(self.artifacts, self.output, self.version)
        self.assertEqual(len(files), 4)
        lines = (self.output / 'SHA256SUMS.txt').read_text().splitlines()
        self.assertEqual(len(lines), 3)
        for line in lines:
            digest, name = line.split('  ')
            self.assertEqual(hashlib.sha256((self.output / name).read_bytes()).hexdigest(), digest)
        with self.assertRaises(FileExistsError):
            release.collect(self.artifacts, self.output, self.version)

    def test_missing_or_extra_artifact_refuses_before_gh(self):
        target = self.artifacts / 'ultima-linux-x64'
        target.rename(self.root / 'missing')
        with patch.object(release, 'gh') as gh, self.assertRaises(ValueError):
            self.publish()
        gh.assert_not_called()
        (self.root / 'missing').rename(target)
        (target / 'extra.txt').write_text('unexpected')
        with patch.object(release, 'gh') as gh, self.assertRaises(ValueError):
            self.publish()
        gh.assert_not_called()
        self.assertFalse(self.output.exists())

    def test_corrupt_archive_and_sidecar_refused(self):
        target = self.artifacts / 'ultima-linux-x64'
        archive = target / release.archive_name(self.version, 'linux-x64')
        original = archive.read_bytes()
        archive.write_bytes(b'changed')
        with self.assertRaisesRegex(ValueError, 'checksum mismatch'):
            release.collect(self.artifacts, self.output, self.version)
        archive.write_bytes(original)
        (target / (archive.name + '.sha256')).write_text('wrong')
        with self.assertRaisesRegex(ValueError, 'checksum record'):
            release.collect(self.artifacts, self.output, self.version)
        self.assertFalse(self.output.exists())

    def test_tag_commit_and_annotated_tag(self):
        with patch.object(release, 'api', side_effect=[
                {'object': {'type': 'tag', 'sha': 'b' * 40}},
                {'object': {'type': 'commit', 'sha': self.commit}}]) as api:
            release.check_tag(self.repo, self.tag, self.commit)
        self.assertEqual(api.call_count, 2)
        with patch.object(release, 'api', return_value={'object': {'type': 'commit', 'sha': 'b' * 40}}):
            with self.assertRaisesRegex(ValueError, 'Remote tag'):
                release.check_tag(self.repo, self.tag, self.commit)

    def simulate(self, fail=None):
        calls = []
        def gh(*args):
            calls.append(args)
            if args[:2] == ('release', 'create'):
                if fail == 'create':
                    raise subprocess.CalledProcessError(1, 'gh')
                self.assertIn('--draft', args)
                self.assertIn('--verify-tag', args)
                self.assertEqual('--prerelease' in args, '-' in self.version)
                return 'draft URL'
            if args[:2] == ('release', 'view'):
                return json.dumps({'databaseId': 123, 'tagName': self.tag,
                                   'isDraft': fail != 'not-draft', 'isPrerelease': '-' in self.version})
            if args[0] == 'api' and '/git/ref/' in args[1]:
                moved = fail == 'moved' and any(c[:2] == ('release', 'create') for c in calls)
                return json.dumps({'object': {'type': 'commit', 'sha': 'b' * 40 if moved else self.commit}})
            if args[0] == 'api' and '/assets?' in args[1]:
                assets = [{'name': p.name, 'size': p.stat().st_size, 'state': 'uploaded',
                           'digest': 'sha256:' + release.file_hash(p)} for p in self.output.iterdir()]
                if fail == 'bad-upload':
                    assets[0]['digest'] = 'sha256:' + '0' * 64
                if fail == 'missing-upload':
                    assets.pop()
                return json.dumps(assets)
            if args[:2] == ('release', 'edit'):
                self.assertIn('--draft=false', args)
                self.assertIn('--latest=false' if '-' in self.version else '--latest', args)
                return 'release URL'
            self.fail(f'Unexpected gh invocation: {args}')
        with patch.object(release, 'gh', side_effect=gh):
            if fail:
                with self.assertRaises((ValueError, subprocess.CalledProcessError)):
                    self.publish()
            else:
                self.publish()
        return calls

    def test_draft_then_verify_then_publish(self):
        calls = self.simulate()
        self.assertEqual(calls[-1][:2], ('release', 'edit'))
        self.assertIn('/assets?', calls[-3][1])
        self.assertIn('/git/ref/', calls[-2][1])

    def test_prerelease_not_latest(self):
        import shutil
        shutil.rmtree(self.artifacts)
        self.artifacts.mkdir()
        self.version = '0.1.0-rc.1'
        self.tag = 'v' + self.version
        self.make_artifacts()
        self.simulate()

    def test_failed_upload_or_moved_tag_never_publishes(self):
        import shutil
        for failure in ('create', 'not-draft', 'bad-upload', 'missing-upload', 'moved'):
            with self.subTest(failure=failure):
                if self.output.exists():
                    shutil.rmtree(self.output)
                calls = self.simulate(failure)
                self.assertFalse(any(c[:2] == ('release', 'edit') for c in calls))

    def test_remote_asset_duplicate_and_size(self):
        expected = {'a': (2, 'a' * 64), 'b': (3, 'b' * 64)}
        a = {'name': 'a', 'size': 2, 'digest': 'sha256:' + 'a' * 64, 'state': 'uploaded'}
        for assets in ([a, a], [a, {'name': 'b', 'size': 2, 'digest': 'sha256:' + 'b' * 64, 'state': 'uploaded'}]):
            with self.assertRaises(ValueError):
                release.verify_uploaded(assets, expected)


if __name__ == '__main__':
    unittest.main()
