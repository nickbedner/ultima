#!/usr/bin/env python3
"""Build and smoke-test a native compiler archive using an explicit LLVM SDK."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys

import package_compiler
import bundle_compiler_dependencies as dependencies

ROOT = Path(__file__).resolve().parents[1]
LLVM_VERSION = '23.1.4'
# Source commit identified by the official llvmorg-23.1.4 release tag.
# Use the commit rather than a moving branch or a host installation.
LLVM_SOURCE_COMMIT = '7a941dfb2877a0b8cf30323fefa85ad019e0b0f5'
LLVM_LICENSE_COMPONENTS = ('llvm', 'clang', 'lld', 'compiler-rt',
                           'libcxx', 'libcxxabi', 'libunwind')
# Official LLVM release development archives (not the Windows installer).
# https://github.com/llvm/llvm-project/releases/expanded_assets/llvmorg-23.1.4
LLVM_ARCHIVES = {
    'windows-x64': ('clang+llvm-23.1.4-x86_64-pc-windows-msvc.tar.xz',
                    '854bffcfc84528e0ee92490ff5c178920abd358a79c3e98f053e41e3e8e4c6d2'),
    'linux-x64': ('LLVM-23.1.4-Linux-X64.tar.xz',
                  '25d814fda50d5fb0084b42be09605d8b1595d49d5e2e03a3345d7e112ff6f9f3'),
    'macos-arm64': ('LLVM-23.1.4-macOS-ARM64.tar.xz',
                    '5d3179db39adeca5b17a34d82708fe976bc60e055b05fe557878fb3fb64d39ef'),
}


def run(*args, env=None):
    command = list(map(str, args))
    print('+', repr(command), flush=True)
    subprocess.run(command, cwd=ROOT, env=env, check=True)


def check_digest(path, expected):
    with path.open('rb') as stream:
        actual = hashlib.file_digest(stream, 'sha256').hexdigest()
    if actual != expected:
        raise ValueError(f'LLVM archive SHA-256 mismatch: {path.name}: {actual}')


def llvm_config(prefix):
    configs = [prefix / directory / 'cmake/llvm/LLVMConfig.cmake'
               for directory in ('lib', 'lib64')]
    found = [path for path in configs if path.is_file()]
    if len(found) != 1:
        raise ValueError(f'Expected exactly one LLVM development CMake package under {prefix}')
    return found[0]


def find_llvm(extracted):
    # Accept a flat archive or a single enclosing release directory. Do not
    # search the host PATH or pick an arbitrary installation from the disk.
    candidates = []
    for prefix in [extracted, *sorted(p for p in extracted.iterdir() if p.is_dir())]:
        if any((prefix / directory / 'cmake/llvm/LLVMConfig.cmake').is_file()
               for directory in ('lib', 'lib64')):
            llvm_config(prefix)
            candidates.append(prefix)
    if len(candidates) != 1:
        raise ValueError(f'Expected one LLVM development archive in {extracted}, found {len(candidates)}')
    return candidates[0].resolve()


def provision(target, work):
    name, digest = LLVM_ARCHIVES[target]
    archive = work / name
    url = f'https://github.com/llvm/llvm-project/releases/download/llvmorg-{LLVM_VERSION}/{name}'
    run('curl', '--fail', '--location', '--retry', '3', '--proto', '=https',
        '--proto-redir', '=https', '--output', archive, url)
    # Never unpack bytes that differ from the reviewed upstream release.
    check_digest(archive, digest)
    extracted = work / 'llvm-sdk'
    extracted.mkdir()
    run('tar', '-xf', archive, '-C', extracted)
    archive.unlink()
    return find_llvm(extracted)


def sdk_notices(prefix):
    # Retain upstream notices even when the main project license is absent.
    # Include Clang's resource tree, where runtime notices may be installed.
    candidates = list(prefix.iterdir())
    for directory in ('share', 'licenses', 'lib/clang', 'lib64/clang'):
        base = prefix / directory
        if base.is_dir():
            candidates.extend(base.rglob('*'))
    return sorted({p for p in candidates
                   if p.name.lower().startswith(('license', 'licence', 'copying', 'notice'))
                   and p.is_file() and p.stat().st_size
                   and p.resolve().is_relative_to(prefix.resolve())})


def license_files(prefix):
    # An existing local SDK may be a different LLVM version. Never substitute
    # the pinned release's license for that SDK without the caller's approval.
    notices = sdk_notices(prefix)
    if not any('Apache License' in p.read_text(encoding='utf-8', errors='replace')
               and 'LLVM' in p.read_text(encoding='utf-8', errors='replace')
               for p in notices):
        raise ValueError(f'No LLVM redistribution license found in {prefix}; supply an explicit --license')
    return notices


def upstream_licenses(work):
    # Some official binary SDKs omit the main license. Retrieve the unmodified
    # component licenses from the exact upstream source revision instead.
    directory = work / 'llvm-source-licenses'
    directory.mkdir()
    notices = []
    for component in LLVM_LICENSE_COMPONENTS:
        path = directory / (component + '-LICENSE.TXT')
        url = (f'https://raw.githubusercontent.com/llvm/llvm-project/'
               f'{LLVM_SOURCE_COMMIT}/{component}/LICENSE.TXT')
        run('curl', '--fail', '--location', '--retry', '3', '--proto', '=https',
            '--proto-redir', '=https', '--connect-timeout', '30', '--max-time', '120',
            '--max-filesize', '1048576', '--output', path, url)
        data = path.read_bytes()
        # Reject error pages, incomplete responses and obviously wrong files.
        # These checks are not an independently pinned content hash.
        if not 8000 <= len(data) <= 1048576 or any(marker not in data for marker in (
                b'The LLVM Project is under the Apache License v2.0 with LLVM Exceptions',
                b'END OF TERMS AND CONDITIONS', b'LLVM Exceptions to the Apache 2.0 License',
                b'Legacy LLVM License', b'University of Illinois/NCSA')):
            raise ValueError(f'Invalid or incomplete upstream LLVM license: {component}')
        data.decode('utf-8')
        print(f'LLVM notice {component}: SHA-256 {hashlib.sha256(data).hexdigest()}', flush=True)
        notices.append(path)
    return notices


def require_sdk(prefix):
    config = llvm_config(prefix)
    suffix = package_compiler.SUFFIX
    clang = prefix / 'bin' / ('clang' + suffix)
    linker = prefix / 'bin' / package_compiler.LINKER
    required = [clang, linker, prefix / 'include/llvm-c/Core.h']
    if os.name == 'nt':
        required.append(prefix / 'bin/llvm-objdump.exe')
    for path in required:
        if not path.is_file():
            raise ValueError(f'Missing LLVM development SDK component: {path}')
    return config, clang


def build_release(target, version, work, llvm_root=None, licenses=()):
    if target != package_compiler.native_target():
        raise ValueError(f'Requested {target}, running on {package_compiler.native_target()}')
    expected = package_compiler.archive_name(version)
    if llvm_root is None and target not in LLVM_ARCHIVES:
        raise ValueError(f'No pinned LLVM development archive for {target}')
    if work.exists() or work.is_symlink():
        raise ValueError(f'Work directory must not exist: {work}')
    work = work.absolute()
    work.mkdir(parents=True)
    prefix = (Path(llvm_root) if llvm_root else provision(target, work)).resolve()
    config, clang = require_sdk(prefix)
    explicit = [p.resolve() for p in licenses]
    if any(not p.is_file() or not p.stat().st_size for p in explicit):
        raise ValueError('Missing or empty redistribution notice')
    if llvm_root is None:
        # The automatically downloaded SDK is version-matched to this source
        # commit. Keep its own notices, plus the official component licenses.
        notices = upstream_licenses(work) + sdk_notices(prefix) + explicit
    else:
        notices = explicit + sdk_notices(prefix) if explicit else license_files(prefix)
    notices = list(dict.fromkeys(p.resolve() for p in notices))
    if any(not p.is_file() or not p.stat().st_size for p in notices):
        raise ValueError('Missing or empty redistribution notice')
    build, stage, bundle, dist = (work / name for name in ('build', 'stage', 'bundle', 'dist'))
    env = os.environ.copy()
    # Preserve SDK variables, not a build-machine override of the linker or
    # compiler. Put the selected LLVM tools first for the build and scanner.
    for key in list(env):
        if key.upper().startswith(('ULTIMA_', 'DYLD_')) or key.upper() in (
                'LD_LIBRARY_PATH', 'LD_PRELOAD', 'LD_AUDIT', 'CC', 'CXX', 'CFLAGS', 'CXXFLAGS', 'LDFLAGS'):
            del env[key]
    env['PATH'] = str(clang.parent) + os.pathsep + env.get('PATH', '')
    if sys.platform == 'darwin' and not env.get('SDKROOT'):
        env['SDKROOT'] = subprocess.check_output(['xcrun', '--sdk', 'macosx', '--show-sdk-path'], text=True).strip()
    run('cmake', '--version', env=env)
    run(clang, '--version', env=env)
    cxx_args = []
    if os.name != 'nt':
        # Static LLVM components require the SDK's matching C++ linker driver.
        cxx_args = ['-DCMAKE_CXX_COMPILER=' + (clang.parent / 'clang++').as_posix()]
    run('cmake', '-S', ROOT, '-B', build, '-G', 'Ninja', *cxx_args,
        '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_TESTING=OFF',
        '-DULTIMA_PORTABLE_TOOLCHAIN=ON', '-DCMAKE_C_COMPILER=' + clang.as_posix(),
        '-DLLVM_DIR=' + config.parent.as_posix(),
        '-DULTIMA_DISTRIBUTION_CLANG=' + clang.as_posix(), env=env)
    run('cmake', '--build', build, '--config', 'Release', '--target', 'Ultima', 'UltimaBuild', env=env)
    run('cmake', '--install', build, '--config', 'Release', '--prefix', stage,
        '--component', 'UltimaToolchain', env=env)
    # Confirm the metadata points at the selected SDK, not a globally installed
    # LLVM package of a different version, in either linkage mode.
    metadata = (build / 'ultima-distribution-Release.txt').read_text(encoding='utf-8').splitlines()
    if len(metadata) != 6:
        raise ValueError('Invalid configured LLVM metadata')
    llvm, _ = dependencies.llvm_metadata_path(metadata[3])
    if not llvm.resolve().is_relative_to(prefix):
        raise ValueError(f'Configured LLVM library escaped the selected SDK: {llvm} (SDK: {prefix})')
    if llvm_root is None and metadata[5] != LLVM_VERSION:
        raise ValueError(f'Expected pinned LLVM {LLVM_VERSION}, got {metadata[5]}')
    notice_args = [arg for p in notices for arg in ('--license', p)]
    run(sys.executable, ROOT / 'tools/bundle_compiler_dependencies.py',
        '--build', build, '--config', 'Release', '--stage', stage,
        '--output', bundle, *notice_args, env=env)
    # Do not expose the downloaded LLVM's bin directory to the extracted smoke
    # tests; keep the original host SDK environment needed for native linking.
    smoke_env = env.copy()
    smoke_env['PATH'] = os.environ.get('PATH', '')
    run(sys.executable, ROOT / 'tools/package_compiler.py', '--bundle', bundle,
        '--output-dir', dist, '--version', version, env=smoke_env)
    archive = dist / expected
    if not archive.is_file() or not archive.stat().st_size or set(dist.iterdir()) != {archive}:
        raise ValueError(f'Packaging did not produce exactly {expected}')
    print(f'Verified compiler archive: {archive}', flush=True)
    return archive


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--target', default=package_compiler.native_target())
    parser.add_argument('--version', required=True)
    parser.add_argument('--work', required=True, type=Path)
    parser.add_argument('--llvm-root', type=Path, help='Use an existing native LLVM development SDK instead of downloading')
    parser.add_argument('--license', action='append', type=Path, default=[], help='Explicit redistribution notice (repeatable)')
    args = parser.parse_args()
    try:
        build_release(args.target, args.version, args.work, args.llvm_root, args.license)
    except (OSError, ValueError, subprocess.SubprocessError) as exc:
        parser.exit(1, f'Compiler release build failed: {exc}\n')


if __name__ == '__main__':
    main()
