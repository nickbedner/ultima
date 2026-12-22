"""Native object-cache correctness and invalidation tests; no timing assertions."""
import concurrent.futures
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import struct
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
case = sys.argv[2]
with tempfile.TemporaryDirectory(prefix='ultima-object-cache-') as directory:
    work = Path(directory)
    cache = work / 'objects'
    source = work / 'unit.ult'
    header = work / 'value.hult'
    header.write_text('const u32 VALUE = 42;\n')
    source.write_text('include "value.hult";\nu32 value() { return VALUE; }\n')

    def run(*args, cwd=work, exe=compiler, ok=True):
        p = subprocess.run([str(exe), *map(str, args)], cwd=cwd,
                           capture_output=True, text=True, timeout=120)
        assert (p.returncode == 0) == ok, (p.returncode, p.stdout[-2000:], p.stderr[-3000:])
        return p

    def record(p):
        return next(json.loads(line) for line in p.stderr.splitlines()
                    if line.startswith('{"version":1,"kind":"compile_profile"'))

    def build(*args, output='unit.obj', src='unit.ult', level='-Odev', expected=None, ok=True, cwd=work, exe=compiler, directory=cache):
        p = run(level, '-c', '--object-cache', directory, '--object-cache-stats',
                '--profile-compile=json', src, '-o', output, *args, cwd=cwd, exe=exe, ok=ok)
        if ok:
            data = record(p)
            status = data['object_cache']['status']
            if expected is not None:
                assert status == expected, (status, p.stderr)
            assert f'Object cache: {status}' in p.stderr
            assert (cwd / output).is_file()
            if status == 'hit':
                for name in ('token_dump','parse','semantic','prepare','ir_generation','optimization','verification','object_generation'):
                    assert data['stages'][name]['calls'] == 0, (name, data)
            else:
                assert data['stages']['parse']['calls'] == 1
                assert data['stages']['object_generation']['calls'] == 1
            return data
        return p

    def bundles():
        return sorted(cache.glob('*.uoc'))

    def entry():
        files = bundles()
        assert len(files) == 1, files
        return files[0]

    def check_bundle(path):
        b = path.read_bytes()
        assert b[:8] == b'ULTOBJ\x01\x00'
        assert b[8:40].hex() == path.stem
        assert hashlib.sha256(b[:-32]).digest() == b[-32:]
        n, = struct.unpack_from('<Q', b, 40)
        pos = 48
        deps = []
        for _ in range(n):
            length, = struct.unpack_from('<Q', b, pos)
            pos += 8
            name = os.fsdecode(b[pos:pos+length]); pos += length
            identity = struct.unpack_from('<QQQ', b, pos); pos += 24
            size, = struct.unpack_from('<Q', b, pos); pos += 8
            data = (work / name).read_bytes()
            assert size == len(data) and hashlib.sha256(data).digest() == b[pos:pos+32]
            pos += 32
            deps.append(name)
        size, = struct.unpack_from('<Q', b, pos); pos += 8
        assert pos + size + 32 == len(b)
        return deps, b[pos:pos+size]

    def execute(obj='unit.obj', expected='42'):
        (work / 'main.ult').write_text('u32 value(); i64 main() { print(value()); return 0; }')
        run('-Odev', 'main.ult', '--link', obj, '-o', 'test.exe')
        p = subprocess.run([str(work / 'test.exe')], cwd=work, capture_output=True, text=True, timeout=20)
        assert p.returncode == 0 and p.stdout.strip() == expected, (p.stdout, p.stderr)

    if case == 'basic':
        d = build('--depfile', 'unit.d', expected='miss')
        assert d['object_cache']['stored']
        old = (work / 'unit.obj').read_bytes()
        deps, obj = check_bundle(entry())
        assert deps == ['unit.ult', 'value.hult'] and obj == old
        (work / 'unit.obj').unlink()
        d = build('--depfile', 'copy.d', output='copy.obj', expected='hit')
        assert not d['object_cache']['stored'] and (work/'copy.obj').read_bytes() == old
        assert (work/'copy.d').read_text().strip() == 'copy.obj: unit.ult value.hult'
        execute('copy.obj')
        # Root contents participate in the key; an old version is reusable.
        previous = source.read_bytes()
        source.write_text('include "value.hult"; u32 value() { return VALUE + 1; }')
        build(expected='miss'); execute(expected='43')
        source.write_bytes(previous)
        build(expected='hit'); execute()
    elif case == 'transitive':
        (work/'leaf.hult').write_text('const u32 VALUE = 42;\n')
        header.write_text('include "leaf.hult";')
        build('--depfile','unit.d',expected='miss'); execute()
        leaf = work/'leaf.hult'; stamp = leaf.stat()
        leaf.write_text('const u32 VALUE = 73;\n')
        os.utime(leaf, ns=(stamp.st_atime_ns, stamp.st_mtime_ns))
        build('--depfile','unit.d',expected='miss'); execute(expected='73')
        assert 'leaf.hult' in (work/'unit.d').read_text()
        build(expected='hit')
        previous = (work/'unit.obj').read_bytes(); saved = entry().read_bytes()
        leaf.unlink()
        p = build(ok=False)
        assert 'Cannot open included file' in p.stderr and entry().read_bytes() == saved
        assert (work/'unit.obj').read_bytes() == previous
    elif case == 'conditional':
        (work/'config.hult').write_text('const CHOOSE = true;')
        (work/'other.hult').write_text('const u32 VALUE = 99;')
        source.write_text('include "config.hult";\n@comptime if (CHOOSE) { include "value.hult"; } else { include "other.hult"; }\nu32 value() { return VALUE; }')
        build('--depfile','unit.d',expected='miss')
        assert 'other.hult' not in (work/'unit.d').read_text()
        (work/'other.hult').write_text('const u32 VALUE = 71;')
        build(expected='hit'); execute()
        (work/'config.hult').write_text('const CHOOSE = false;')
        build('--depfile','unit.d',expected='miss'); execute(expected='71')
        assert 'other.hult' in (work/'unit.d').read_text() and 'value.hult' not in (work/'unit.d').read_text()
        header.unlink(); build(expected='hit')
    elif case == 'alias':
        alias = work/'alias.hult'
        os.link(header, alias)
        source.write_text('include "value.hult"; include "alias.hult"; u32 value() { return VALUE; }')
        build(expected='miss')
        assert 'alias.hult' in check_bundle(entry())[0]
        build(expected='hit')
        # Same bytes, different physical identity: no longer the same guard.
        content = alias.read_bytes(); alias.unlink(); alias.write_bytes(content)
        p = build(ok=False)
        assert 'duplicate' in p.stderr.lower(), p.stderr
        alias.unlink(); os.link(header,alias); build(expected='hit')
    elif case == 'options':
        for level in ('-O0','-Odev','-O2','-O3','-Os','-Oz'):
            build(level=level, expected='miss'); build(level=level, expected='hit')
        for cpu in ('generic','native'):
            build('--cpu',cpu,expected='miss'); build('--cpu',cpu,expected='hit')
        if platform.machine().lower() in ('x86_64','amd64'):
            build('--features','+sse2',expected='miss'); build('--features','+sse2',expected='hit')
            build('--features','-avx',expected='miss'); build('--features','-avx',expected='hit')
    elif case == 'corruption':
        build(expected='miss'); original = entry().read_bytes()
        damaged = bytearray(original); damaged[-33] ^= 1
        for bad in (bytes(damaged),original[:57],b'bad'):
            entry().write_bytes(bad); build(expected='miss'); check_bundle(entry())
            assert entry().read_bytes() == original
        # Even a checksum-consistent malformed record must be rejected safely.
        for offset in (40,48):
            damaged = bytearray(original[:-32]); struct.pack_into('<Q', damaged, offset, 2**64-1)
            entry().write_bytes(damaged+hashlib.sha256(damaged).digest())
            build(expected='miss'); assert entry().read_bytes() == original
        build(expected='hit'); execute()
    elif case == 'concurrent':
        with concurrent.futures.ThreadPoolExecutor(max_workers=6) as pool:
            results = list(pool.map(lambda i: build(output=f'out{i}.obj'), range(12)))
        assert all(d['object_cache']['status'] in ('hit','miss') for d in results)
        assert all((work/f'out{i}.obj').read_bytes() == (work/'out0.obj').read_bytes() for i in range(12))
        check_bundle(entry()); assert not list(cache.glob('*.tmp.*'))
        with concurrent.futures.ThreadPoolExecutor(max_workers=6) as pool:
            list(pool.map(lambda i: build(output=f'warm{i}.obj',expected='hit'), range(6)))
    elif case == 'errors':
        build(expected='miss'); saved = entry().read_bytes(); previous = (work/'unit.obj').read_bytes()
        header.write_text('this is not valid Ultima')
        build(ok=False)
        assert entry().read_bytes() == saved and (work/'unit.obj').read_bytes() == previous
        header.write_text('const u32 VALUE = 42;\n'); build(expected='hit')
        # A failed dependency-file write never publishes a new bundle.
        source.write_text('include "value.hult"; u32 value() { return VALUE + 1; }')
        build('--depfile','missing/dep.d',ok=False)
        assert len(bundles()) == 1
        build(expected='miss')
        for args in (('--object-cache',cache,'unit.ult'),('--object-cache',cache,'--check','-c','unit.ult'),('--object-cache-stats','-c','unit.ult'),('--object-cache',cache,'--object-cache',cache,'-c','unit.ult')):
            run(*args,ok=False)
    elif case == 'bypass':
        build('--dump-tokens',expected='bypass'); assert not bundles()
        build(expected='miss'); build('--dump-tokens',expected='bypass'); build(expected='hit')
        source.write_text('void do_asm() { asm { nop; }; }')
        for _ in range(2):
            d=build(expected='bypass'); assert not d['object_cache']['stored']
        assert len(bundles()) == 1
    elif case == 'output_alias':
        original = source.read_bytes(); h = header.read_bytes()
        build(output='unit.ult',ok=False); assert source.read_bytes() == original
        build(expected='miss')
        build(output='value.hult',ok=False); assert header.read_bytes() == h
        build('--depfile','value.hult',ok=False); assert header.read_bytes() == h
        build('--depfile','same.obj',output='same.obj',ok=False)
        previous = entry().read_bytes()
        build(output=str(entry()),ok=False)
        assert entry().read_bytes() == previous
        build(expected='hit')
    elif case == 'cwd':
        for name, value in (('a',42),('b',73)):
            path = work/name; path.mkdir()
            (path/'unit.ult').write_bytes(source.read_bytes())
            (path/'value.hult').write_text(f'const u32 VALUE = {value};')
            build(cwd=path,expected='miss'); build(cwd=path,expected='hit')
        assert len(bundles()) == 2 and (work/'a/unit.obj').read_bytes() != (work/'b/unit.obj').read_bytes()
    elif case == 'toolchain':
        build(expected='miss')
        copied = work/compiler.name; shutil.copy2(compiler,copied)
        if os.name == 'nt':
            dll = compiler.parent/'LLVM-C.dll'
            if dll.is_file(): shutil.copy2(dll,work/dll.name)
        build(exe=copied,expected='miss'); build(exe=copied,expected='hit')
        assert len(bundles()) == 2
    elif case == 'header_cache':
        tokens=work/'tokens'; tokens.mkdir()
        args=('--header-cache',tokens,'--header-cache-stats')
        p=build(*args,expected='miss'); assert p['object_cache']['stored']
        assert list(tokens.iterdir())
        build(*args,expected='hit')
        source.write_text(source.read_text()+'\n// changed root only\n')
        build(*args,expected='miss'); build(*args,expected='hit')
    elif case == 'unavailable':
        inaccessible = work/'no-directory'; inaccessible.write_text('not a directory')
        for _ in range(2):
            d=build(directory=inaccessible,expected='miss'); assert not d['object_cache']['stored']
            d=build(directory=work/'missing'/'cache',expected='bypass'); assert not d['object_cache']['stored']
        execute()
    else:
        raise AssertionError(case)
