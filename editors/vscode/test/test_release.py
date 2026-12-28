import json
import hashlib
from pathlib import Path
import tempfile
import unittest
import zipfile
import sys
import stat
import importlib.util

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import release

stage_spec = importlib.util.spec_from_file_location('e2e_stage', Path(__file__).parent / 'e2e/stage.py')
e2e_stage = importlib.util.module_from_spec(stage_spec)
stage_spec.loader.exec_module(e2e_stage)


class ReleaseTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name) / 'stage'
        release.stage(release.ROOT, self.root)
        self.manifest = release.check(self.root)
        self.archive = Path(self.tmp.name) / 'test.vsix'

    def fake_vsix(self, extra=None, omit=None, wrong_identity=False, modified=None, manifest_changes=None, symlink=None):
        m = self.manifest
        with zipfile.ZipFile(self.archive, 'w') as z:
            version = '9.9.9' if wrong_identity else m['version']
            z.writestr('extension.vsixmanifest', f'<PackageManifest><Metadata><Identity Publisher="{m["publisher"]}" Id="{m["name"]}" Version="{version}" /></Metadata></PackageManifest>')
            z.writestr('[Content_Types].xml', '<Types/>')
            for rel in release.FILES:
                if rel != omit:
                    data = b'changed' if rel == modified else (self.root / rel).read_bytes()
                    if rel == 'package.json' and manifest_changes:
                        data = json.dumps({**m, **manifest_changes}).encode('utf-8')
                    entry = release.packed_path(rel)
                    if rel == symlink:
                        entry = zipfile.ZipInfo(entry)
                        entry.create_system = 3
                        entry.external_attr = (stat.S_IFLNK | 0o777) << 16
                    z.writestr(entry, data)
            if extra:
                z.writestr(extra, 'unwanted')

    def test_tag_and_changelog(self):
        release.check(self.root, 'vscode-v' + self.manifest['version'])
        for tag in ('v1.0.0', 'vscode-v0.0.0', 'vscode-v0.10.0-rc1'):
            with self.assertRaisesRegex(ValueError, 'Tag'):
                release.check(self.root, tag)
        (self.root / 'CHANGELOG.md').write_text('# Changelog\n', encoding='utf-8')
        with self.assertRaisesRegex(ValueError, 'changelog'):
            release.check(self.root)

    def test_new_module_requires_review(self):
        (self.root / 'server/new.js').write_text('// new', encoding='utf-8')
        with self.assertRaisesRegex(ValueError, 'allowlist'):
            release.check(self.root)

    def test_missing_runtime_file(self):
        (self.root / 'server/main.js').unlink()
        with self.assertRaisesRegex(ValueError, 'Missing'):
            release.check(self.root)

    def test_valid_archive(self):
        self.fake_vsix()
        release.verify(self.archive, self.root, self.manifest)

    def test_extra_missing_or_modified_archive_files(self):
        for kwargs in ({'extra':'extension/.env'}, {'extra':'extension/build/Ultima.exe'}, {'omit':'server/main.js'}, {'modified':'client/connection.js'}):
            with self.subTest(kwargs=kwargs):
                self.fake_vsix(**kwargs)
                with self.assertRaises(ValueError):
                    release.verify(self.archive, self.root, self.manifest)

    def test_wrong_identity(self):
        self.fake_vsix(wrong_identity=True)
        with self.assertRaisesRegex(ValueError, 'identity'):
            release.verify(self.archive, self.root, self.manifest)

    def test_marketplace_icon(self):
        (self.root / 'media/icon.png').write_bytes(b'not a png')
        with self.assertRaisesRegex(ValueError, 'PNG'):
            release.check(self.root)

    def test_marketplace_gate(self):
        self.archive = self.archive.with_name(f"ultima-language-{self.manifest['version']}.vsix")
        self.fake_vsix()
        checksum = self.archive.with_name(self.archive.name + '.sha256')
        checksum.write_text(hashlib.sha256(self.archive.read_bytes()).hexdigest() + '  ' + self.archive.name + '\n', encoding='ascii')
        tag = 'vscode-v' + self.manifest['version']
        publisher = self.manifest['publisher']
        release.marketplace_check(self.root, tag, self.archive, publisher)
        for bad_tag, bad_publisher in [(None, publisher), ('v1.0.0', publisher), (tag, ''), (tag, 'other-publisher')]:
            with self.subTest(tag=bad_tag, publisher=bad_publisher):
                with self.assertRaises(ValueError):
                    release.marketplace_check(self.root, bad_tag, self.archive, bad_publisher)
        checksum.write_text('bad checksum', encoding='ascii')
        with self.assertRaisesRegex(ValueError, 'checksum'):
            release.marketplace_check(self.root, tag, self.archive, publisher)

    def test_marketplace_gate_rejects_wrong_archive(self):
        self.fake_vsix()
        with self.assertRaisesRegex(ValueError, 'filename'):
            release.marketplace_check(self.root, 'vscode-v' + self.manifest['version'], self.archive, self.manifest['publisher'])

    def test_runtime_manifest_fields(self):
        for changes in ({'capabilities': {}}, {'extensionDependencies': ['other.extension']},
                        {'browser': 'another.js'}, {'enabledApiProposals': ['test']}):
            with self.subTest(changes=changes):
                self.fake_vsix(manifest_changes=changes)
                with self.assertRaisesRegex(ValueError, 'Manifest mismatch'):
                    release.verify(self.archive, self.root, self.manifest)

    def test_source_trust_policy(self):
        (self.root / 'package.json').write_text(json.dumps({**self.manifest, 'capabilities': {}}), encoding='utf-8')
        with self.assertRaisesRegex(ValueError, 'trust policy'):
            release.check(self.root)

    def test_archive_rejects_symlinks(self):
        self.fake_vsix(symlink='extension.js')
        with self.assertRaisesRegex(ValueError, 'non-regular'):
            release.verify(self.archive, self.root, self.manifest)

    def test_archive_rejects_excessive_size(self):
        f = self.root / 'extension.js'
        f.write_bytes(b'x' * (release.MAX_PACKED_FILE + 1))
        self.fake_vsix()
        with self.assertRaisesRegex(ValueError, 'size limits'):
            release.verify(self.archive, self.root, self.manifest)

    def test_cross_platform_staging_revalidates_source(self):
        self.archive = self.archive.with_name(f"ultima-language-{self.manifest['version']}.vsix")
        self.fake_vsix()
        checksum = self.archive.with_name(self.archive.name + '.sha256')
        def write_checksum():
            checksum.write_text(hashlib.sha256(self.archive.read_bytes()).hexdigest() + '  ' + self.archive.name + '\n', encoding='ascii')
        write_checksum()
        js = self.root / 'extension.js'
        js.write_bytes(js.read_bytes().replace(b'\r\n', b'\n').replace(b'\n', b'\r\n'))
        dest = Path(self.tmp.name) / 'editor-stage'
        e2e_stage.stage(self.archive.parent, dest, self.root)
        self.assertTrue((dest / 'extension.js').is_file())
        for options in ({'modified': 'extension.js'}, {'manifest_changes': {'capabilities': {}}}, {'wrong_identity': True}):
            self.fake_vsix(**options)
            write_checksum()
            rejected = Path(self.tmp.name) / 'rejected-stage'
            with self.assertRaises(ValueError):
                e2e_stage.stage(self.archive.parent, rejected, self.root)
            self.assertFalse(rejected.exists())

    def test_publication_policy(self):
        for version in ('0.62.0', '0.99.1'):
            self.assertEqual(release.publication_policy({'version': version}), 'preview')
            self.assertEqual(release.publication_policy({'version': version}, True), 'preview')
        for version in ('1.0.0', '2.3.4'):
            with self.assertRaisesRegex(ValueError, 'integration approval'):
                release.publication_policy({'version': version})
            self.assertEqual(release.publication_policy({'version': version}, True), 'stable')

    def test_stage_excludes_local_files(self):
        (self.root / '.env').write_text('private', encoding='utf-8')
        (self.root / 'build').mkdir()
        (self.root / 'build/Ultima.exe').write_bytes(b'compiler')
        dest = Path(self.tmp.name) / 'clean'
        release.stage(self.root, dest)
        self.assertEqual(set(release.FILES), {p.relative_to(dest).as_posix() for p in dest.rglob('*') if p.is_file()})


if __name__ == '__main__':
    unittest.main()
