#!/usr/bin/env python3
"""Bundle a native LLVM toolchain into a new, relocatable Ultima installation."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
WINDOWS = os.name == 'nt'
MAC = sys.platform == 'darwin'
SUFFIX = '.exe' if WINDOWS else ''


def run(*args):
    result = subprocess.run([str(a) for a in args], text=True, encoding='utf-8',
                            errors='replace', capture_output=True, timeout=180)
    if result.returncode:
        raise ValueError(f'{args[0]} failed ({result.returncode}):\n{result.stdout}{result.stderr}')
    return result.stdout.strip()


def tool(name):
    path = shutil.which(name)
    if not path:
        raise ValueError(f'Required tool not found: {name}')
    return path


def inside(path, root):
    return path.resolve().is_relative_to(root.resolve())


def llvm_name(name):
    return bool(re.match(r'(?i)^(?:lib)?(?:llvm|clang|lto)(?:[-.0-9_]|$)', name))


def system_library(path):
    if llvm_name(path.name) or llvm_name(path.resolve().name):
        return False
    if WINDOWS:
        return inside(path, Path(os.environ.get('SystemRoot', r'C:\Windows')))
    if MAC:
        return any(inside(path, Path(p)) for p in ('/usr/lib', '/System/Library'))
    # Distro-owned system libraries remain host prerequisites. A dedicated
    # LLVM directory underneath /usr/lib is different from the system libdir.
    if any(re.fullmatch(r'llvm(?:-[0-9.]+)?', part) for part in path.resolve().parts):
        return False
    return any(inside(path, Path(p)) for p in ('/lib', '/lib64', '/usr/lib', '/usr/lib64'))


def quote_cmake(path):
    value = Path(path).as_posix()
    # CMake list separators and newlines are not portable installation paths.
    if any(c in value for c in ';\n\r') or ']==]' in value:
        raise ValueError(f'Unsupported path for dependency scanner: {value}')
    return '[==[' + value + ']==]'


def scan(executables, libraries, directories=(), objdump=None):
    with tempfile.TemporaryDirectory(prefix='ultima dependency scan ') as temp:
        src = Path(temp) / 'input.cmake'
        out = Path(temp) / 'dependencies.txt'
        text = ''
        for name, paths in [('executables', executables), ('libraries', libraries),
                            ('directories', directories), ('objdump', [objdump] if objdump else [])]:
            text += f'set(scan_{name} ' + ' '.join(map(quote_cmake, paths)) + ')\n'
        src.write_text(text, encoding='utf-8')
        run(tool('cmake'), '-Dscan_input=' + str(src), '-Dscan_output=' + str(out),
            '-P', ROOT / 'cmake/ScanCompilerDependencies.cmake')
        return [Path(line) for line in out.read_text(encoding='utf-8').splitlines() if line]


def copy_file(src, dest):
    if dest.exists():
        # Do not silently replace colliding SONAMEs or toolchain components.
        with src.open('rb') as a, dest.open('rb') as b:
            if hashlib.file_digest(a, 'sha256').digest() != hashlib.file_digest(b, 'sha256').digest():
                raise ValueError(f'Conflicting bundle file: {dest.name}')
        return
    shutil.copy2(src, dest)


def elf_relocate(path, packaged, library):
    info = run(tool('readelf'), '-d', path)
    needed = re.findall(r'\(NEEDED\).*?\[([^\]]+)\]', info)
    if any('/' in name for name in needed):
        raise ValueError(f'Absolute or path-qualified ELF dependency: {path}')
    rpaths = re.findall(r'\((?:RPATH|RUNPATH)\).*?\[([^\]]*)\]', info)
    desired = '$ORIGIN' if library else '$ORIGIN/../lib'
    # Either relative spelling resolves to lib/ when the binary is in lib/.
    equivalent = {desired, '$ORIGIN/../lib'} if library else {desired}
    entries = [entry for rpath in rpaths for entry in rpath.split(':')]
    if (any(entry not in equivalent for entry in entries)
            or (packaged.intersection(needed) and not entries)):
        run(tool('patchelf'), '--set-rpath', desired, path)


def mac_relocate(path, packaged, library):
    args = []
    own_id = None
    if library:
        ids = run(tool('otool'), '-D', path).splitlines()[1:]
        if ids:
            own_id = ids[0].strip()
            args.extend(('-id', '@rpath/' + path.name))
    for line in run(tool('otool'), '-L', path).splitlines():
        match = re.match(r'\s+(.+) \(compatibility version ', line)
        if not match:
            continue
        old = match.group(1)
        if old == own_id or old.startswith(('/usr/lib/', '/System/Library/')):
            continue
        name = Path(old).name
        if name not in packaged:
            raise ValueError(f'Unbundled Mach-O dependency {old} in {path}')
        new = ('@loader_path/' if library else '@loader_path/../lib/') + name
        if old != new:
            args.extend(('-change', old, new))
    # Remove build-machine search paths. All non-system loads use loader_path.
    info = run(tool('otool'), '-l', path)
    for old in dict.fromkeys(re.findall(r'cmd LC_RPATH\s+cmdsize \d+\s+path (.+?) \(offset \d+\)', info)):
        args.extend(('-delete_rpath', old))
    if args:
        run(tool('install_name_tool'), *args, path)
        run(tool('codesign'), '--force', '--sign', '-', path)


def llvm_metadata_path(value):
    static = value.startswith('static:')
    path = Path(value[7:] if static else value)
    if static and (WINDOWS or path.suffix != '.a'):
        raise ValueError('Invalid static LLVM metadata')
    if not path.is_absolute() or not path.is_file():
        raise ValueError(f'Invalid LLVM library metadata: {path}')
    return path, static


def metadata(build, config):
    lines = (build / f'ultima-distribution-{config}.txt').read_text(encoding='utf-8').splitlines()
    if len(lines) != 6:
        raise ValueError('Invalid portable build metadata')
    llvm, static = llvm_metadata_path(lines[3])
    compiler, builder, clang, tools_dir = map(Path, (*lines[:3], lines[4]))
    if any(not p.is_absolute() or not p.is_file() for p in (compiler, builder, clang)) or not tools_dir.is_absolute() or not tools_dir.is_dir():
        raise ValueError('Build Ultima and UltimaBuild before bundling; LLVM tools must exist')
    return compiler, builder, clang, llvm, tools_dir, lines[5], static


def bundle(build, config, stage, output, licenses, extra_roots=()):
    if not (WINDOWS or MAC or sys.platform.startswith('linux')):
        raise ValueError('Native Windows, Linux and macOS builds only')
    build, stage, output = (p.absolute() for p in (build, stage, output))
    if output.exists() or output.is_symlink() or inside(output, stage):
        raise ValueError('Output must be a new directory outside the install stage')
    if not re.fullmatch(r"[A-Za-z0-9_-]+", config):
        raise ValueError("Invalid build configuration")
    compiler, builder, clang, llvm, tools_dir, llvm_version, static = metadata(build, config)
    # Use matching native Clang and LLD from the build toolchain, not PATH.
    linker_name = ('lld-link.exe' if WINDOWS else 'ld64.lld' if MAC else 'ld.lld')
    linker = clang.parent / linker_name
    if not linker.is_file():
        linker = tools_dir / linker_name
    if not linker.is_file():
        raise ValueError(f'Missing matching LLVM linker: {linker_name}')
    # Matching majors are needed for bitcode and LTO interoperability.
    major = llvm_version.split('.')[0]
    clang_version = re.search(r'clang version (\d+)', run(clang, '--version'))
    linker_version = re.search(r'LLD (\d+)', run(linker, '--version'))
    if not major.isdigit() or not clang_version or not linker_version or any(
            match.group(1) != major for match in (clang_version, linker_version)):
        raise ValueError(f'Clang and LLD must match LLVM major version {major}')
    resource = Path(run(clang, '-print-resource-dir'))
    if not (resource / 'include/stddef.h').is_file():
        raise ValueError(f'Missing Clang resource headers: {resource}')
    if not licenses or any(not p.is_file() or p.stat().st_size == 0 for p in licenses):
        raise ValueError('Supply the LLVM license and notices for redistributed dependencies')
    for name in ('Ultima', 'UltimaBuild'):
        if not (stage / 'bin' / (name + SUFFIX)).is_file():
            raise ValueError('Install the UltimaToolchain CMake component first')
    if not (stage / 'lib/ultima/ultima-runtime.obj').is_file():
        raise ValueError('Missing installed runtime object')
    if any(p.is_symlink() for p in stage.rglob('*')):
        raise ValueError('Install stage must not contain symlinks')
    roots = [clang.resolve().parent.parent, tools_dir.resolve().parent,
             llvm.resolve().parent, *[p.resolve() for p in extra_roots]]
    # Search paths are only for scanning the original binaries. No fallback
    # search directories are supplied for the relocated installation.
    directories = list(dict.fromkeys([clang.parent, tools_dir, llvm.parent,
                                     *[r / 'bin' for r in extra_roots],
                                     *[r / 'lib' for r in extra_roots], *extra_roots]))
    objdump = tools_dir / 'llvm-objdump.exe' if WINDOWS else None
    if objdump and not objdump.is_file():
        objdump = None  # CMake can use native dumpbin instead.
    llvm_libraries = [] if static else [llvm]
    dependencies = scan([compiler, builder, clang, linker], llvm_libraries, directories, objdump)
    selected = {*llvm_libraries, *[p for p in dependencies if not system_library(p)]}
    # Windows development builds place a copy of LLVM-C.dll beside Ultima.
    # Accept that copy only if its bytes agree with the selected LLVM target.
    for candidate in ([] if static else list(selected)):
        if (candidate.resolve() != llvm.resolve() and candidate.name.casefold() == llvm.name.casefold()
                and candidate.parent.resolve() in {compiler.parent.resolve(), builder.parent.resolve()}):
            with candidate.open('rb') as a, llvm.open('rb') as b:
                if hashlib.file_digest(a, 'sha256').digest() != hashlib.file_digest(b, 'sha256').digest():
                    raise ValueError(f'Build-tree LLVM copy differs from configured library: {candidate}')
            selected.remove(candidate)
    for p in selected:
        if not any(inside(p, root) for root in roots):
            raise ValueError(f'Unapproved redistributable library: {p}; supply --extra-root and its license')
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='ultima bundle ', dir=output.parent) as temp:
        dest = Path(temp) / 'relocated installation'
        shutil.copytree(stage, dest)
        bin_dir, lib_dir = dest / 'bin', dest / 'lib'
        library_dir = bin_dir if WINDOWS else lib_dir
        copy_file(clang, bin_dir / ('clang' + SUFFIX))
        copy_file(linker, bin_dir / linker_name)
        resource_dest = lib_dir / 'clang' / resource.name
        shutil.copytree(resource, resource_dest)
        names = set()
        for src in sorted(selected):
            # Materialize loader aliases as files so ZIP extraction also works.
            for name in {src.name, src.resolve().name}:
                copy_file(src, library_dir / name)
                names.add(name)
        executables = [bin_dir / (n + SUFFIX) for n in ('Ultima', 'UltimaBuild', 'clang')]
        executables.append(bin_dir / linker_name)
        libraries = [library_dir / n for n in sorted(names)]
        if not WINDOWS:
            relocate = mac_relocate if MAC else elf_relocate
            for p in executables:
                relocate(p, names, False)
            for p in libraries:
                relocate(p, names, True)
        # Reject build-host LLVM fallback, even when it happens to be installed.
        for dep in scan(executables, libraries, objdump=objdump):
            if not inside(dep, dest) and (dep.name.casefold() in {n.casefold() for n in names} or not system_library(dep)):
                raise ValueError(f'Relocated bundle resolves external dependency: {dep}')
        staged_clang = executables[2]
        if Path(run(staged_clang, '-print-resource-dir')).resolve() != resource_dest.resolve():
            raise ValueError('Clang did not select the bundled resource directory')
        run(staged_clang, '--version')
        run(executables[-1], '--version')
        if static:
            # Only the verified native dependency bundler writes this marker.
            # The archive gate also executes the extracted compiler.
            marker = dest / 'share/doc/ultima/llvm-static.txt'
            with marker.open('xb') as stream:
                stream.write(b'Ultima links LLVM native components statically.\n')
        notice_dir = dest / 'share/licenses/llvm'
        notice_dir.mkdir(parents=True)
        for index, license_path in enumerate(licenses):
            copy_file(license_path, notice_dir / f'{index+1}-{license_path.name}')
        if output.exists():
            raise ValueError('Output already exists')
        dest.rename(output)
    return output


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--build', required=True, type=Path)
    p.add_argument('--config', default='Release')
    p.add_argument('--stage', required=True, type=Path)
    p.add_argument('--output', required=True, type=Path)
    p.add_argument('--license', required=True, action='append', type=Path,
                   help='LLVM license or additional redistributed dependency notice (repeatable)')
    p.add_argument('--extra-root', action='append', default=[], type=Path,
                   help='Approved additional native library directory or toolchain prefix')
    a = p.parse_args()
    try:
        print(bundle(a.build, a.config, a.stage, a.output, a.license, a.extra_root))
    except (OSError, ValueError, subprocess.SubprocessError) as exc:
        p.exit(1, f'Bundle failed: {exc}\n')


if __name__ == '__main__':
    main()
