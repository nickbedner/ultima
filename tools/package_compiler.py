#!/usr/bin/env python3
"""Create and smoke-test a native Ultima release archive before publishing it."""
import argparse
import gzip
import hashlib
import os
from pathlib import Path
import platform
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import zipfile


SUFFIX = '.exe' if os.name == 'nt' else ''
LINKER = 'lld-link.exe' if os.name == 'nt' else 'ld64.lld' if sys.platform == 'darwin' else 'ld.lld'


def native_target():
    system = {'Windows': 'windows', 'Linux': 'linux', 'Darwin': 'macos'}.get(platform.system())
    arch = {'amd64': 'x64', 'x86_64': 'x64', 'arm64': 'arm64', 'aarch64': 'arm64'}.get(platform.machine().lower())
    if not system or not arch:
        raise ValueError('Unsupported native release platform')
    return f'{system}-{arch}'


def archive_name(version):
    if not re.fullmatch(r'(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)(?:-[A-Za-z0-9]+(?:[.-][A-Za-z0-9]+)*)?', version):
        raise ValueError('Expected version such as 0.1.0 or 0.1.0-rc.1 (without v)')
    return f'ultima-{version}-{native_target()}' + ('.zip' if os.name == 'nt' else '.tar.gz')


def portable_name(name):
    for part in name.split('/'):
        if (not part or part in ('.', '..') or part.endswith(('.', ' '))
                or any(c in '<>:"\\|?*' or ord(c) < 32 for c in part)
                or re.fullmatch(r'(?i)CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9]', part.split('.')[0])):
            raise ValueError(f'Nonportable archive path: {name}')


def file_hash(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def inventory(root):
    if root.is_symlink() or not root.is_dir():
        raise ValueError('Expected a regular bundle directory')
    files, seen = {}, set()
    for path in sorted(root.rglob('*')):
        name = path.relative_to(root).as_posix()
        portable_name(name)
        info = path.lstat()
        if name.casefold() in seen:
            raise ValueError(f'Case-insensitive path collision: {name}')
        seen.add(name.casefold())
        if stat.S_ISLNK(info.st_mode) or getattr(info, 'st_file_attributes', 0) & 0x400:
            raise ValueError(f'Symlink or reparse point: {name}')
        if stat.S_ISDIR(info.st_mode):
            continue
        if not stat.S_ISREG(info.st_mode):
            raise ValueError(f'Not a regular file: {name}')
        mode = 0o755 if info.st_mode & 0o111 else 0o644
        files[name] = (info.st_size, file_hash(path), mode)
    return files


def require_bundle(files):
    required = ['LICENSE', 'lib/ultima/ultima-runtime.obj', 'lib/ultima/src/runtime.c',
                'lib/ultima/include/ultima_base.h', 'lib/ultima/include/cpu_features.h',
                'lib/ultima/lib/math.hult', 'lib/ultima/lib/vector_math.hult',
                'share/doc/ultima/compiler-installation.md', 'share/doc/ultima/hello.ult',
                'bin/' + LINKER]
    required += ['bin/' + name + SUFFIX for name in ('Ultima', 'UltimaBuild', 'clang')]
    for name in required:
        if name not in files or not files[name][0]:
            raise ValueError(f'Missing or empty bundle file: {name}')
    if not any(re.fullmatch(r'lib/clang/[^/]+/include/stddef\.h', n) and v[0] for n,v in files.items()):
        raise ValueError('Missing Clang resource headers')
    lib_dir = 'bin/' if os.name == 'nt' else 'lib/'
    marker = 'share/doc/ultima/llvm-static.txt'
    static = marker in files
    if static:
        contents = b'Ultima links LLVM native components statically.\n'
        if os.name == 'nt' or files[marker][:2] != (len(contents), hashlib.sha256(contents).hexdigest()):
            raise ValueError('Invalid static LLVM linkage marker')
    elif not any(n.startswith(lib_dir) and '/' not in n[len(lib_dir):]
                 and re.match(r'(?i)(?:lib)?llvm(?:[-.0-9_]|$)', n[len(lib_dir):]) and v[0]
                 for n,v in files.items()):
        raise ValueError('Missing LLVM shared library')
    if not any(n.startswith('share/licenses/llvm/') and v[0] for n,v in files.items()):
        raise ValueError('Missing LLVM redistribution notices')
    if os.name != 'nt':
        for name in required:
            if name.startswith('bin/') and files[name][2] != 0o755:
                raise ValueError(f'Not executable: {name}')


def write_archive(bundle, path, files):
    # Explicit regular-file members only; never archive links or host metadata.
    if path.suffix == '.zip':
        with zipfile.ZipFile(path, 'w', compression=zipfile.ZIP_DEFLATED, compresslevel=6) as archive:
            for name, (size, _, mode) in files.items():
                info = zipfile.ZipInfo('ultima/' + name)
                info.create_system = 3
                info.external_attr = (stat.S_IFREG | mode) << 16
                info.compress_type = zipfile.ZIP_DEFLATED
                info.file_size = size
                with archive.open(info, 'w', force_zip64=size >= 2**31) as dest, (bundle/name).open('rb') as src:
                    shutil.copyfileobj(src, dest)
    else:
        with path.open('wb') as raw, gzip.GzipFile(filename='', fileobj=raw, mode='wb', mtime=0) as compressed:
            with tarfile.open(fileobj=compressed, mode='w', format=tarfile.PAX_FORMAT) as archive:
                for name, (size, _, mode) in files.items():
                    info = tarfile.TarInfo('ultima/' + name)
                    info.size, info.mode = size, mode
                    with (bundle/name).open('rb') as src:
                        archive.addfile(info, src)


def extract_verified(path, dest, files):
    # Extract only the exact inventory we just archived, without extractall.
    remaining = dict(files)
    dest.mkdir()

    def extract(name, size, mode, src):
        if not name.startswith('ultima/') or name[7:] not in remaining:
            raise ValueError(f'Unexpected or duplicate archive member: {name}')
        rel = name[7:]
        expected_size, digest, expected_mode = remaining.pop(rel)
        if size != expected_size or mode != expected_mode:
            raise ValueError(f'Archive metadata mismatch: {name}')
        target = dest / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        with target.open('xb') as out:
            shutil.copyfileobj(src, out)
        if target.stat().st_size != size or file_hash(target) != digest:
            raise ValueError(f'Archive content mismatch: {name}')
        if os.name != 'nt':
            target.chmod(mode)

    if path.suffix == '.zip':
        with zipfile.ZipFile(path) as archive:
            for item in archive.infolist():
                mode = item.external_attr >> 16
                if not stat.S_ISREG(mode):
                    raise ValueError('Archive contains a nonregular member')
                with archive.open(item) as src:
                    extract(item.filename, item.file_size, stat.S_IMODE(mode), src)
    else:
        with tarfile.open(path, 'r:gz') as archive:
            for item in archive:
                if not item.isfile():
                    raise ValueError('Archive contains a nonregular member')
                with archive.extractfile(item) as src:
                    extract(item.name, item.size, item.mode, src)
    if remaining:
        raise ValueError('Archive is missing inventory files')


def clean_environment():
    # Retain native SDK variables (INCLUDE/LIB on Windows, SDKROOT on macOS)
    # and PATH for OS tools, but remove compiler and dynamic-loader overrides.
    excluded = {'LD_LIBRARY_PATH', 'LD_PRELOAD', 'LD_AUDIT', 'CPATH',
                'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH', 'LIBRARY_PATH',
                'COMPILER_PATH', 'GCC_EXEC_PREFIX', 'CCC_OVERRIDE_OPTIONS'}
    return {k:v for k,v in os.environ.items() if k.upper() not in excluded
            and not k.upper().startswith(('ULTIMA_', 'DYLD_', 'CLANG_CONFIG_FILE_'))}


def run(cwd, env, *args, failure=False):
    result = subprocess.run([str(a) for a in args], cwd=cwd, env=env,
                            text=True, encoding='utf-8', errors='replace',
                            capture_output=True, timeout=180)
    if (result.returncode != 0) != failure or result.returncode < 0 or result.returncode > 255:
        raise ValueError(f'Smoke command failed: {args!r} (exit {result.returncode})\n{result.stdout}\n{result.stderr}')
    return result


def smoke(bundle, work):
    """Run actual production tools, with no inputs from the source checkout."""
    work.mkdir()
    env = clean_environment()
    compiler, builder, clang = (bundle/'bin'/(n+SUFFIX) for n in ('Ultima','UltimaBuild','clang'))
    def command(*args, **kw):
        return run(work, env, *args, **kw)
    def program(name, expected='42'):
        path = work / (name + SUFFIX)
        if not path.is_file() or command(path).stdout.strip() != expected:
            raise ValueError(f'Incorrect smoke program output: {name}')
    resource = Path(command(clang, '-print-resource-dir').stdout.strip()).resolve()
    if resource.parent != (bundle/'lib/clang').resolve() or not (resource/'include/stddef.h').is_file():
        raise ValueError('Clang resource directory escaped the extracted bundle')
    command(clang, '--version')
    command(bundle/'bin'/LINKER, '--version')
    # Exercise a real resource header and the native SDK/linker as well.
    (work/'native.c').write_text('#include <stddef.h>\n#include <stdio.h>\nint main(void) { printf("42\\n"); return sizeof(size_t)==0; }\n', encoding='utf-8')
    command(clang, 'native.c', '-fuse-ld=lld', '-o', 'native'+SUFFIX)
    program('native')
    # Compile the exact sample shipped to users, not a duplicate fixture.
    shutil.copyfile(bundle/'share/doc/ultima/hello.ult', work/'hello.ult')
    command(compiler, '--check', 'hello.ult')
    command(compiler, 'hello.ult', '-o', 'hello'+SUFFIX)
    program('hello', 'Hello, world!')
    (work/'value.hult').write_text('i64 answer() { return 42; }\n', encoding='utf-8')
    (work/'main with spaces.ult').write_text('include "value.hult";\ni64 main() { print(answer()); return 0; }\n', encoding='utf-8')
    (work/'invalid.ult').write_text('i64 main() { return missing_release_symbol; }\n', encoding='utf-8')
    command(compiler, '--check', 'main with spaces.ult')
    rejected = command(compiler, '--check', 'invalid.ult', failure=True)
    if rejected.returncode != 1 or 'unknown identifier: missing_release_symbol' not in rejected.stdout + rejected.stderr:
        raise ValueError('Invalid source was not rejected with the expected diagnostic')
    command(compiler, '-c', 'main with spaces.ult', '-o', 'single.obj', '--depfile', 'single.d')
    if not (work/'single.obj').stat().st_size or 'value.hult' not in (work/'single.d').read_text(encoding='utf-8'):
        raise ValueError('Object or header dependency was not emitted')
    for name, flags in [('direct', []), ('runtime-source', ['--runtime-source'])]:
        command(compiler, *flags, 'main with spaces.ult', '-o', name+SUFFIX)
        program(name)
    (work/'shared.hult').write_text('u32 answer();\n', encoding='utf-8')
    (work/'answer.ult').write_text('include "shared.hult";\nu32 answer() { return 42; }\n', encoding='utf-8')
    (work/'multi.ult').write_text('include "shared.hult";\ni64 main() { print(answer()); return 0; }\n', encoding='utf-8')
    command(builder, '-j', '2', '-o', 'multi'+SUFFIX, 'multi.ult', 'answer.ult')
    program('multi')
    shutil.copytree(bundle/'lib/ultima/lib', work/'lib')
    (work/'math.ult').write_text('include "lib/vector_math.hult";\ninclude "lib/vector_geometry.hult";\ni64 main() { if (length(vec3(3, 4, 0)) != 5) return 1; print(42); return 0; }\n', encoding='utf-8')
    command(compiler, 'math.ult', '-o', 'math'+SUFFIX)
    program('math')


def package(bundle, output_dir, version):
    if bundle.is_symlink() or getattr(bundle.lstat(), 'st_file_attributes', 0) & 0x400:
        raise ValueError('Bundle must not be a link or reparse point')
    bundle, output_dir = bundle.resolve(), output_dir.resolve()
    if output_dir.is_relative_to(bundle):
        raise ValueError('Output directory must be outside the bundle')
    name = archive_name(version)
    output = output_dir/name
    if output.exists() or output.is_symlink():
        raise ValueError(f'Release archive already exists: {output}')
    files = inventory(bundle)
    require_bundle(files)
    output_dir.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='ultima archive ', dir=output_dir) as temp:
        archive = Path(temp)/name
        write_archive(bundle, archive, files)
        # A different path, with spaces, outside the checkout/install tree.
        with tempfile.TemporaryDirectory(prefix='ultima extracted ') as relocated:
            extracted = Path(relocated)/'relocated installation'
            extract_verified(archive, extracted, files)
            smoke(extracted, Path(relocated)/'unrelated project')
            if inventory(bundle) != files:
                raise ValueError('Bundle changed during packaging')
        # Same-filesystem hard link publishes only the completed archive and
        # never overwrites an existing output (including a concurrent writer).
        os.link(archive, output)
    return output


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--bundle', required=True, type=Path)
    p.add_argument('--output-dir', required=True, type=Path)
    p.add_argument('--version', required=True)
    a = p.parse_args()
    try:
        print(package(a.bundle, a.output_dir, a.version))
    except (OSError, ValueError, subprocess.SubprocessError, tarfile.TarError, zipfile.BadZipFile) as exc:
        p.exit(1, f'Packaging failed: {exc}\n')


if __name__ == '__main__':
    main()
