#!/usr/bin/env python3
"""Validate and package a universal Ultima VSIX with Microsoft's vsce."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import struct
import stat
import tempfile
import xml.etree.ElementTree as ET
import zipfile

ROOT = Path(__file__).resolve().parents[1]
VSCE = '@vscode/vsce@4.1.1'
FILES = (
    'package.json', 'README.md', 'CHANGELOG.md', 'IDE-PROTOCOL.md', 'LICENSE', 'media/icon.png',
    'media/getting-started.md', 'projects.js', 'testing.js', 'testing-cases.js', 'benchmarks.js', 'code-inspection.js', 'object-metrics.js', 'native-profile.js', 'flamegraph.js', 'memory-profile.js', 'memory-errors.js', 'binary-inspection.js', 'archive-inspection.js', 'linker-map.js', 'size-explorer.js', 'build-performance.js', 'profile-history.js', 'profile-capture.js', 'profile-dashboard.js', 'profile-bisect.js', 'correctness-bisect.js', 'dependency-graph.js', 'extension.js', 'command-groups.js', 'tooling.js', 'lifetime.js', 'process-runner.js', 'editing.js', 'checker.js', 'diagnostics.js', 'debugger.js', 'navigation.js',
    'structure.js', 'client/structure.js', 'assistance.js', 'documentation.js', 'includes.js', 'client/include-fixes.js', 'client/include-organization.js', 'references.js', 'semantic.js', 'occurrences.js', 'build-run.js', 'cmake.js', 'toolchain.js',
    'language-configuration.json', 'syntaxes/ultima.tmLanguage.json', 'snippets/ultima.json',
    'client/connection.js', 'client/compiler-queries.js', 'client/compiler-diagnostics.js', 'client/compiler-inlay.js', 'client/compiler-hierarchy.js', 'client/compiler-codelens.js', 'client/compiler-session.js', 'client/session.js', 'client/providers.js', 'client/semantic.js',
    'cmake/Ultima.cmake', 'cmake/UltimaCompile.cmake',
    'client/occurrences.js', 'server/main.js', 'server/service.js', 'server/documents.js',
    'server/transport.js', 'server/workspace.js', 'client/workspace.js',
)
VERSION = re.compile(r'(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)')
METADATA = {'extension.vsixmanifest', '[Content_Types].xml'}
MAX_PACKED_FILE = 8 * 1024 * 1024
MAX_PACKED_TOTAL = 32 * 1024 * 1024
# Validate fields that affect extension host activation, execution and trust,
# including fields absent from the source manifest. vsce may add packaging metadata.
MANIFEST_FIELDS = (
    'publisher', 'name', 'version', 'main', 'engines', 'contributes',
    'activationEvents', 'icon', 'galleryBanner', 'repository', 'homepage', 'bugs',
    'capabilities', 'extensionKind', 'extensionDependencies', 'extensionPack',
    'dependencies', 'browser', 'enabledApiProposals', 'enableProposedApi',
    'api', 'preview',
)
# vsce normalizes documentation names and adds .txt to an extensionless license.
PACKED_NAMES = {'README.md': 'readme.md', 'CHANGELOG.md': 'changelog.md', 'LICENSE': 'LICENSE.txt'}

def packed_path(rel):
    return 'extension/' + PACKED_NAMES.get(rel, rel)


def check(root=ROOT, tag=None):
    for rel in FILES:
        file = root / rel
        if not file.is_file() or file.is_symlink() or not file.resolve().is_relative_to(root.resolve()):
            raise ValueError('Missing or unsafe runtime file: ' + rel)
    manifest = json.loads((root / 'package.json').read_text(encoding='utf-8'))
    version = manifest['version']
    if not VERSION.fullmatch(version):
        raise ValueError('Expected a stable major.minor.patch version')
    if tag is not None and tag != 'vscode-v' + version:
        raise ValueError(f'Tag {tag!r} does not match vscode-v{version}')
    if manifest['name'] != 'ultima-language' or not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9-]*', manifest['publisher']):
        raise ValueError('Unexpected extension identity')
    if any(manifest.get(key) for key in ('dependencies', 'extensionPack', 'extensionDependencies', 'browser', 'enabledApiProposals', 'enableProposedApi')):
        raise ValueError('Review packaging allowlist before adding dependencies')
    if manifest.get('capabilities', {}).get('untrustedWorkspaces', {}).get('supported') != 'limited':
        raise ValueError('Review workspace trust policy before packaging')
    if not re.search(r'^##\s+' + re.escape(version) + r'\s*$', (root / 'CHANGELOG.md').read_text(encoding='utf-8'), re.M):
        raise ValueError('Missing matching changelog entry')
    icon = manifest.get('icon')
    if icon != 'media/icon.png':
        raise ValueError('Unexpected Marketplace icon path')
    header = (root / icon).read_bytes()[:24]
    if len(header) != 24 or header[:16] != b'\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR' or struct.unpack('>II', header[16:]) != (256, 256):
        raise ValueError('Expected a 256x256 PNG Marketplace icon')
    paths = [manifest['main'], icon, *[x['configuration'] for x in manifest['contributes']['languages']],
             *[x['path'] for key in ('grammars', 'snippets') for x in manifest['contributes'][key]]]
    paths += [step['media']['markdown'] for walk in manifest['contributes'].get('walkthroughs', []) for step in walk['steps'] if 'markdown' in step['media']]
    if any(p.removeprefix('./') not in FILES for p in paths):
        raise ValueError('Manifest references a file outside the runtime allowlist')
    # Require an explicit review when a new runtime JS module is introduced.
    actual = {p.relative_to(root).as_posix() for pattern in ('*.js', 'client/*.js', 'server/*.js') for p in root.glob(pattern)}
    if actual != {p for p in FILES if p.endswith('.js')}:
        raise ValueError('Runtime JS files differ from packaging allowlist')
    return manifest


def stage(root, dest):
    dest.mkdir()
    for rel in FILES:
        target = dest / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(root / rel, target)


def verify(archive, root, manifest, *, normalize_line_endings=False):
    expected = {packed_path(p) for p in FILES}
    with zipfile.ZipFile(archive) as z:
        names = [i.filename for i in z.infolist() if not i.is_dir()]
        if len(names) != len(set(names)) or set(names) != expected | METADATA:
            raise ValueError('Unexpected, duplicate or missing VSIX files: ' + str(set(names) ^ (expected | METADATA)))
        entries = [i for i in z.infolist() if not i.is_dir()]
        if any(i.file_size > MAX_PACKED_FILE or i.flag_bits & 1 for i in entries) or sum(i.file_size for i in entries) > MAX_PACKED_TOTAL:
            raise ValueError('VSIX exceeds size limits or contains encrypted files')
        if any(i.create_system == 3 and stat.S_IFMT(i.external_attr >> 16) not in (0, stat.S_IFREG) for i in entries):
            raise ValueError('VSIX contains a non-regular file')
        if z.testzip() is not None:
            raise ValueError('Corrupt VSIX')
        packed = json.loads(z.read('extension/package.json'))
        for key in MANIFEST_FIELDS:
            if packed.get(key) != manifest.get(key):
                raise ValueError('Manifest mismatch: ' + key)
        identity = ET.fromstring(z.read('extension.vsixmanifest')).find('.//{*}Identity')
        if identity is None or any(identity.get(k) != manifest[v] for k, v in [('Publisher','publisher'), ('Id','name'), ('Version','version')]):
            raise ValueError('VSIX identity mismatch')
        if identity.get('TargetPlatform') not in (None, '', 'universal'):
            raise ValueError('Expected a universal VSIX')
        ET.fromstring(z.read('[Content_Types].xml'))
        for rel in FILES:
            # vsce may normalize package metadata and documentation links.
            if rel in ('package.json', 'README.md', 'CHANGELOG.md'):
                continue
            archived, source = z.read(packed_path(rel)), (root / rel).read_bytes()
            if normalize_line_endings and not rel.endswith('.png'):
                archived, source = (b.replace(b'\r\n', b'\n') for b in (archived, source))
            if archived != source:
                raise ValueError('Packaged file differs from source: ' + rel)


def package(root, manifest):
    npx = shutil.which('npx.cmd' if os.name == 'nt' else 'npx')
    if not npx:
        raise ValueError('Install Node.js 22 or newer (including npm/npx) first')
    name = f"{manifest['name']}-{manifest['version']}.vsix"
    dist = root / 'dist'
    dist.mkdir(exist_ok=True)
    if dist.is_symlink():
        raise ValueError('Refusing symlinked dist directory')
    # Package outside the source tree, so untracked files can never leak into a release.
    with tempfile.TemporaryDirectory(prefix='ultima-vsix-') as tmp:
        staged = Path(tmp) / 'extension'
        stage(root, staged)
        subprocess.run([npx, '--yes', '--package', VSCE, '--', 'vsce', 'package',
                        '--no-dependencies', '--allow-missing-repository', '--no-rewrite-relative-links', '--out', '../' + name],
                       cwd=staged, check=True)
        archive = Path(tmp) / name
        verify(archive, staged, manifest)
        digest = hashlib.sha256(archive.read_bytes()).hexdigest()
        # Avoid following pre-existing output symlinks; only promote verified files.
        with tempfile.TemporaryDirectory(prefix='.release-', dir=dist) as out:
            pending = Path(out) / name
            checksum = Path(out) / (name + '.sha256')
            shutil.copyfile(archive, pending)
            checksum.write_text(f'{digest}  {name}\n', encoding='ascii', newline='\n')
            os.replace(pending, dist / name)
            os.replace(checksum, dist / checksum.name)
    print(f'Packaged and verified: {dist / name}')


def marketplace_check(root, tag, archive, publisher):
    if not tag or not archive or not publisher:
        raise ValueError('Marketplace requires an exact release tag, archive and confirmed publisher')
    manifest = check(root, tag)
    if publisher != manifest['publisher']:
        raise ValueError('Confirmed publisher does not match package.json')
    expected_name = f"{manifest['name']}-{manifest['version']}.vsix"
    if archive.name != expected_name:
        raise ValueError('Unexpected Marketplace archive filename')
    checksum = archive.with_name(archive.name + '.sha256')
    expected = hashlib.sha256(archive.read_bytes()).hexdigest() + '  ' + archive.name
    if checksum.read_text(encoding='ascii').strip() != expected:
        raise ValueError('Marketplace archive checksum mismatch')
    verify(archive, root, manifest)
    return manifest


def publication_policy(manifest, integration_approved=False):
    """A human acceptance gate, not proof that integration tests ran."""
    if int(manifest['version'].split('.')[0]) == 0:
        return 'preview'
    if not integration_approved:
        raise ValueError('Stable publication requires explicit native integration approval; see RELEASE-READINESS.md')
    return 'stable'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('command', choices=['check', 'package', 'verify', 'marketplace-check', 'publication-policy'])
    parser.add_argument('--tag', help='Require exact extension release tag')
    parser.add_argument('--archive', type=Path, help='VSIX to verify')
    parser.add_argument('--publisher', help='Explicitly confirmed Marketplace publisher ID')
    parser.add_argument('--integration-approved', action='store_true', help='Maintainer confirms completed native acceptance checklist')
    args = parser.parse_args()
    try:
        manifest = check(ROOT, args.tag)
        if args.command == 'publication-policy':
            if not args.tag:
                parser.error('publication-policy requires --tag')
            print(publication_policy(manifest, args.integration_approved))
        elif args.command == 'marketplace-check':
            marketplace_check(ROOT, args.tag, args.archive, args.publisher)
            print('Marketplace archive and publisher checks passed')
        elif args.command == 'package':
            package(ROOT, manifest)
        elif args.command == 'verify':
            if not args.archive:
                parser.error('verify requires --archive')
            verify(args.archive, ROOT, manifest)
        else:
            print('Release checks passed: vscode-v' + manifest['version'])
    except (ValueError, KeyError, OSError, subprocess.CalledProcessError, zipfile.BadZipFile, ET.ParseError) as exc:
        parser.exit(1, f'Release failed: {exc}\n')


if __name__ == '__main__':
    main()
