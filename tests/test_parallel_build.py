"""End-to-end tests using the actual compiler and native linker."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess
import sys
import tempfile

build = Path(sys.argv[1]).resolve()
case = sys.argv[2]
with tempfile.TemporaryDirectory(prefix='ultima parallel ') as directory:
    work = Path(directory)
    (work / 'shared.hult').write_text('u32 left();\nu32 right();\nconst u32 BASE = 19;\n')
    (work / 'left.ult').write_text('include "shared.hult";\nu32 left() { return BASE; }\n')
    (work / 'right.ult').write_text('include "shared.hult";\nu32 right() { return 23; }\n')
    (work / 'main with spaces.ult').write_text('include "shared.hult";\ni64 main() { print(left() + right()); return 0; }\n')
    sources = ('main with spaces.ult', 'left.ult', 'right.ult')
    cache = ('--object-cache', 'cache objects', '--object-cache-stats')
    output = work / 'program with spaces.exe'

    def run(*args, ok=True):
        p = subprocess.run([str(build), *map(str, args)], cwd=work, capture_output=True, text=True, timeout=120)
        assert (p.returncode == 0) == ok, (p.returncode, p.stdout[-3000:], p.stderr[-3000:])
        assert not list(work.glob('*.ultima-build-*')) or case == 'concurrent'
        return p

    def compile(*args, dest=output, units=sources, ok=True):
        return run('-Odev', '-j', '2', '-o', dest, *args, *units, ok=ok)

    def execute(path=output, expected='42'):
        p = subprocess.run([str(path)], cwd=work, capture_output=True, text=True, timeout=20)
        assert p.returncode == 0 and p.stdout.strip() == expected, (p.returncode, p.stdout, p.stderr)

    if case == 'basic':
        compile(); execute()
        run('-O2', '-j', '1', '-o', output, *sources); execute()
        assert not (work / 'main.obj').exists()
    elif case == 'cache':
        (work / 'headers').mkdir()
        args = (*cache, '--header-cache', 'headers')
        p = compile(*args); execute()
        assert p.stderr.count('Object cache: miss, stored') == 3, p.stderr
        p = compile(*args); execute()
        assert p.stderr.count('Object cache: hit') == 3, p.stderr
        (work / 'left.ult').write_text('include "shared.hult";\nu32 left() { return BASE + 1; }\n')
        p = compile(*args); execute(expected='43')
        assert p.stderr.count('Object cache: hit') == 2 and p.stderr.count('Object cache: miss, stored') == 1, p.stderr
        (work / 'shared.hult').write_text('u32 left();\nu32 right();\nconst u32 BASE = 20;\n')
        p = compile(*args); execute(expected='44')
        assert p.stderr.count('Object cache: miss, stored') == 3, p.stderr
    elif case in ('link_cache', 'link_cache_failure'):
        stamp = work / 'native sdk.stamp'
        stamp.write_text('integration test toolchain\n')
        args = (*cache, '--link-cache', 'link records', '--link-cache-stamp', str(stamp))
        p = compile(*args); execute()
        assert 'Link cache: miss' in p.stdout and 'Link cache: stored' in p.stdout
        previous = output.read_bytes(); mtime = output.stat().st_mtime_ns
        p = compile(*args); execute()
        assert 'Link cache: hit' in p.stdout and 'UltimaBuild: linking' not in p.stdout
        assert p.stderr.count('Object cache: hit') == 3
        assert output.read_bytes() == previous and output.stat().st_mtime_ns == mtime
        if case == 'link_cache_failure':
            (work / 'left.ult').write_text('bad declaration!\n')
            p = compile(*args, ok=False)
            assert 'Link cache: hit' not in p.stdout and 'UltimaBuild: linking' not in p.stdout
            assert output.read_bytes() == previous; execute()
            p = compile(*args, units=(sources[0], sources[2]), ok=False)
            assert 'Link failed' in p.stderr and output.read_bytes() == previous
            execute()
        else:
            (work / 'left.ult').write_text('include "shared.hult";\nu32 left() { return BASE + 1; }\n')
            p = compile(*args); execute(expected='43')
            assert 'Link cache: miss' in p.stdout and p.stderr.count('Object cache: hit') == 2
            stamp.write_text('changed toolchain stamp\n')
            p = compile(*args); execute(expected='43')
            assert 'Link cache: miss' in p.stdout and p.stderr.count('Object cache: hit') == 3
            p = compile(*args); assert 'Link cache: hit' in p.stdout
    elif case in ('failure', 'link_failure'):
        compile(); original = output.read_bytes()
        if case == 'failure':
            (work / 'left.ult').write_text('not a valid declaration!\n')
            p = compile(ok=False)
            assert 'Compilation failed:' in p.stderr and 'linking' not in p.stdout
        else:
            p = compile(units=sources[:2], ok=False)
            assert 'Link failed' in p.stderr
        assert output.read_bytes() == original
        execute()
    elif case == 'external':
        (work / 'external.c').write_text('int native_answer(void) { return 42; }\n')
        (work / 'main with spaces.ult').write_text('extern i32 native_answer();\ni64 main() { print(native_answer()); return 0; }\n')
        compile('--link', 'external.c', '--runtime-source', units=(sources[0],)); execute()
    elif case == 'concurrent':
        def one(n):
            dest = work / f'program-{n}.exe'
            compile(*cache, dest=dest); execute(dest)
        with ThreadPoolExecutor(max_workers=3) as pool:
            list(pool.map(one, range(3)))
        assert not list(work.glob('*.ultima-build-*'))
    elif case == 'options':
        for args in (('-j','0'),('-j','65'),('-j','-1'),('-j','abc'),('--object-cache-stats',),('--header-cache-stats',),('--unknown',),('-O1','-O2')):
            p = run(*args, '-o', output, *sources, ok=False)
            assert p.returncode == 2
        old = (work / 'shared.hult').read_bytes()
        compile(dest=work / 'shared.hult', ok=False)
        assert (work / 'shared.hult').read_bytes() == old
        run('--compiler', 'missing compiler', '-o', output, *sources, ok=False)
        assert not output.exists()
    else:
        raise AssertionError(case)
