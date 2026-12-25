import json
import hashlib
from pathlib import Path
import tempfile
import unittest
import zipfile
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import release


class ReleaseTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name) / 'stage'
        release.stage(release.ROOT, self.root)
        self.manifest = release.check(self.root)
        self.archive = Path(self.tmp.name) / 'test.vsix'

    def fake_vsix(self, extra=None, omit=None, wrong_identity=False, modified=None):
        m = self.manifest
        with zipfile.ZipFile(self.archive, 'w') as z:
            version = '9.9.9' if wrong_identity else m['version']
            z.writestr('extension.vsixmanifest', f'<PackageManifest><Metadata><Identity Publisher="{m["publisher"]}" Id="{m["name"]}" Version="{version}" /></Metadata></PackageManifest>')
            z.writestr('[Content_Types].xml', '<Types/>')
            for rel in release.FILES:
                if rel != omit:
                    z.writestr(release.packed_path(rel), b'changed' if rel == modified else (self.root / rel).read_bytes())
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

    def test_stage_excludes_local_files(self):
        (self.root / '.env').write_text('private', encoding='utf-8')
        (self.root / 'build').mkdir()
        (self.root / 'build/Ultima.exe').write_bytes(b'compiler')
        dest = Path(self.tmp.name) / 'clean'
        release.stage(self.root, dest)
        self.assertEqual(set(release.FILES), {p.relative_to(dest).as_posix() for p in dest.rglob('*') if p.is_file()})


if __name__ == '__main__':
    unittest.main()
