#!/usr/bin/env python3
"""Verify native build artifacts and publish a complete compiler release."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import stat
import subprocess

TARGETS = {'windows-x64': '.zip', 'linux-x64': '.tar.gz', 'macos-arm64': '.tar.gz'}
VERSION = re.compile(r'(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)(?:-[A-Za-z0-9]+(?:[.-][A-Za-z0-9]+)*)?')
SHA = re.compile(r'[0-9a-f]{40}')
MAX_ASSET = 2 * 1024**3


def version_for_tag(tag):
    if not tag.startswith('v') or not VERSION.fullmatch(tag[1:]):
        raise ValueError('Expected compiler tag v0.1.0 or v0.1.0-rc.1')
    return tag[1:]


def archive_name(version, target):
    if not VERSION.fullmatch(version) or target not in TARGETS:
        raise ValueError('Invalid compiler version or target')
    return f'ultima-{version}-{target}{TARGETS[target]}'


def regular(path):
    info = path.lstat()
    if (not stat.S_ISREG(info.st_mode) or getattr(info, 'st_file_attributes', 0) & 0x400
            or not 0 < info.st_size < MAX_ASSET):
        raise ValueError(f'Expected a nonempty regular release asset under 2 GiB: {path}')
    return info.st_size


def file_hash(path):
    regular(path)
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def checksum_line(path):
    return f'{file_hash(path)}  {path.name}\n'


def exact_directory(path, names):
    info = path.lstat()
    if not stat.S_ISDIR(info.st_mode) or getattr(info, 'st_file_attributes', 0) & 0x400:
        raise ValueError(f'Expected a regular directory: {path}')
    actual = {p.name for p in path.iterdir()}
    if actual != set(names):
        raise ValueError(f'Unexpected or missing files in {path}: {sorted(actual ^ set(names))}')


def record(dist, version, target):
    name = archive_name(version, target)
    exact_directory(dist, [name])
    path = dist / name
    with (dist / (name + '.sha256')).open('x', encoding='ascii', newline='\n') as stream:
        stream.write(checksum_line(path))


def collect(artifacts, output, version):
    """Verify precisely one checksummed archive per expected matrix job."""
    exact_directory(artifacts, ['ultima-' + target for target in TARGETS])
    verified = []
    for target in TARGETS:
        directory = artifacts / ('ultima-' + target)
        name = archive_name(version, target)
        exact_directory(directory, [name, name + '.sha256'])
        path, sidecar = directory / name, directory / (name + '.sha256')
        if regular(sidecar) != 64 + 2 + len(name) + 1:
            raise ValueError(f'Invalid checksum record: {sidecar}')
        line = checksum_line(path)
        if sidecar.read_bytes() != line.encode('ascii'):
            raise ValueError(f'Archive checksum mismatch: {name}')
        verified.append((path, line))
    output.mkdir()  # Never overwrite an existing release staging directory.
    try:
        for path, line in verified:
            dest = output / path.name
            shutil.copyfile(path, dest)
            if checksum_line(dest) != line:
                raise ValueError(f'Archive changed during staging: {path.name}')
        (output / 'SHA256SUMS.txt').write_text(''.join(sorted(line for _, line in verified)), encoding='ascii', newline='\n')
    except BaseException:
        shutil.rmtree(output)
        raise
    return [output / path.name for path, _ in verified] + [output / 'SHA256SUMS.txt']


def gh(*args):
    return subprocess.check_output(['gh', *map(str, args)], text=True)


def api(endpoint):
    return json.loads(gh('api', endpoint))


def check_tag(repo, tag, commit):
    if not SHA.fullmatch(commit):
        raise ValueError('Expected the checked-out commit SHA')
    obj = api(f'repos/{repo}/git/ref/tags/{tag}')['object']
    for _ in range(8):
        if obj['type'] == 'commit' and obj['sha'] == commit:
            return
        if obj['type'] != 'tag' or not SHA.fullmatch(obj['sha']):
            break
        obj = api(f'repos/{repo}/git/tags/{obj["sha"]}')['object']
    raise ValueError('Remote tag does not identify the verified build commit')


def verify_uploaded(assets, expected):
    if not isinstance(assets, list) or len(assets) != len(expected):
        raise ValueError('Unexpected number of uploaded release assets')
    seen = set()
    for asset in assets:
        name = asset.get('name')
        if name not in expected or name in seen:
            raise ValueError(f'Unexpected or duplicate uploaded asset: {name}')
        seen.add(name)
        size, digest = expected[name]
        if (asset.get('state') != 'uploaded' or asset.get('size') != size
                or asset.get('digest') != 'sha256:' + digest):
            raise ValueError(f'Uploaded asset verification failed: {name}')


def publish(repo, tag, commit, artifacts, output):
    version = version_for_tag(tag)
    if not re.fullmatch(r'[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+', repo):
        raise ValueError('Expected GitHub OWNER/REPO')
    files = collect(artifacts, output, version)
    expected = {path.name: (regular(path), file_hash(path)) for path in files}
    check_tag(repo, tag, commit)
    preview = '-' in version
    notes = ('Prebuilt Ultima production compiler and build driver for Windows x64, Linux x64 '
             'and Apple Silicon macOS. Extract the archive for your platform; see '
             '`ultima/share/doc/ultima/compiler-installation.md` for SDK requirements and usage. '
             'Verify the archive using SHA256SUMS.txt. LLVM and Clang are bundled; native '
             'system libraries and platform SDKs are still required. The VS Code extension '
             'and experimental self-hosted compiler are not included.')
    # gh release create refuses an existing release. Never upload with --clobber
    # or delete an existing draft/release as part of an automated retry.
    gh('release', 'create', tag, *files, '--repo', repo, '--draft', '--verify-tag',
       '--latest=false', '--title', 'Ultima ' + version, '--notes', notes,
       *(['--prerelease'] if preview else []))
    # The server's own hashes protect the transfer. Failure leaves a draft,
    # never a publicly visible partially uploaded compiler release.
    draft = json.loads(gh('release', 'view', tag, '--repo', repo,
                          '--json', 'databaseId,isDraft,isPrerelease,tagName'))
    release_id = draft.get('databaseId')
    if (type(release_id) is not int or release_id <= 0 or draft.get('tagName') != tag
            or draft.get('isDraft') is not True or draft.get('isPrerelease') is not preview):
        raise ValueError('Expected a new draft for the exact compiler tag')
    verify_uploaded(api(f'repos/{repo}/releases/{release_id}/assets?per_page=100'), expected)
    check_tag(repo, tag, commit)
    gh('release', 'edit', tag, '--repo', repo, '--draft=false', '--verify-tag',
       '--latest=false' if preview else '--latest')
    print(f'Published https://github.com/{repo}/releases/tag/{tag}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    subs = parser.add_subparsers(dest='command', required=True)
    p = subs.add_parser('version'); p.add_argument('--tag', required=True)
    p = subs.add_parser('record'); p.add_argument('--dist', type=Path, required=True)
    p.add_argument('--version', required=True); p.add_argument('--target', required=True)
    p = subs.add_parser('publish')
    for arg in ('repo', 'tag', 'commit'):
        p.add_argument('--' + arg, required=True)
    for arg in ('artifacts', 'output'):
        p.add_argument('--' + arg, type=Path, required=True)
    args = parser.parse_args()
    try:
        if args.command == 'version':
            print(version_for_tag(args.tag))
        elif args.command == 'record':
            record(args.dist, args.version, args.target)
        else:
            publish(args.repo, args.tag, args.commit, args.artifacts, args.output)
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError) as exc:
        parser.exit(1, f'Compiler release failed: {exc}\n')


if __name__ == '__main__':
    main()
