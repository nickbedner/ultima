"""Incremental link tests using real native C object workers and linker (POSIX).

No Ultima frontend or LLVM installation is required for these cases.
"""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile

build, fixture, clang = (Path(p).resolve() for p in sys.argv[1:4])
case = sys.argv[4]
with tempfile.TemporaryDirectory(prefix='ultima link cache ') as directory:
    work = Path(directory)
    env = dict(os.environ, ULTIMA_TEST_EVENT_LOG=str(work / 'events.log'))
    main = work / 'main.ult'
    main.write_text('int answer(void); int main(void) { return answer()!=42; }\n')
    other = work / 'answer.ult'
    other.write_text('int answer(void) { return 42; }\n')
    stamp = work / 'native sdk.stamp'
    stamp.write_text('test toolchain version 1\n')
    output = work / 'program with spaces.exe'
    cache = work / 'link records'
    opts = ('--link-cache', str(cache), '--link-cache-stamp', str(stamp))
    units = ('main.ult', 'answer.ult')

    def run(*args, dest=output, sources=units, status=None, ok=True, extra_env=None, cache_opts=opts):
        p = subprocess.run([str(build), '--compiler', str(fixture), '-j', '2', '-o', str(dest),
                            *cache_opts, *args, *sources], cwd=work, env=dict(env, **(extra_env or {})),
                           capture_output=True, text=True, timeout=45)
        assert (p.returncode == 0) == ok, (p.returncode, p.stdout, p.stderr)
        if status:
            assert 'Link cache: '+status in p.stdout, p.stdout
            assert ('UltimaBuild: linking ' in p.stdout) == (status != 'hit'), p.stdout
        return p

    def execute(expected=0, dest=output):
        assert subprocess.run([str(dest)], cwd=work, timeout=10).returncode == expected

    def record():
        entries = list(cache.glob('*.ulc'))
        assert len(entries) == 1, entries
        return entries[0]

    if case == 'basic':
        run(status='miss'); execute()
        original = output.read_bytes(); before = output.stat().st_mtime_ns
        assert record().stat().st_size == 104
        run(status='hit'); execute()
        assert output.read_bytes() == original and output.stat().st_mtime_ns == before
        # A changed source that generates identical object bytes can reuse the link.
        other.write_text('int answer(void) { return 42; }\n// no object change\n')
        run(status='hit'); execute()
        # Changed object bytes force a new native link.
        other.write_text('int answer(void) { return 43; }\n')
        run(status='miss'); execute(1)
        run(status='hit'); execute(1)
        run(status='miss', sources=tuple(reversed(units))); execute(1)
    elif case == 'invalidation':
        run(status='miss'); run(status='hit')
        old = stamp.stat()
        stamp.write_text('test toolchain version 2\n')
        os.utime(stamp, ns=(old.st_atime_ns, old.st_mtime_ns))
        run(status='miss'); run(status='hit')
        run(status='miss', extra_env={'ULTIMA_TEST_LINK_ENV': 'changed'})
        run(status='hit', extra_env={'ULTIMA_TEST_LINK_ENV': 'changed'})
        # Missing stamp is not a usable cache key, but normal linking works.
        stamp.unlink(); run(status='bypass'); execute()
    elif case == 'output':
        run(status='miss'); run(status='hit')
        old = output.stat()
        with output.open('ab') as f: f.write(b'corrupt trailing bytes')
        os.utime(output, ns=(old.st_atime_ns, old.st_mtime_ns))
        run(status='miss'); execute(); run(status='hit')
        output.unlink(); run(status='miss'); execute(); run(status='hit')
        run(status='miss', dest=work / 'different.exe'); execute(dest=work / 'different.exe')
    elif case == 'corruption':
        run(status='miss')
        entry = record(); correct = entry.read_bytes()
        for data in (b'', correct[:-1], correct[:40]+bytes(32)+correct[72:], correct+b'x'):
            entry.write_bytes(data)
            run(status='miss'); execute(); run(status='hit')
        shutil.rmtree(cache)
        cache.write_text('not a directory')
        p = run(status='miss'); assert 'Link cache: not stored' in p.stdout
        execute()
    elif case == 'external':
        # Use an explicit object and a self-contained archive. The native
        # object's content, not its timestamp, controls invalidation.
        extra = work / 'extra.c'; obj = work / 'extra.o'
        extra.write_text('int answer(void) { return 42; }\n')
        def compile_extra():
            subprocess.run([str(clang), '-c', str(extra), '-o', str(obj)], check=True)
        compile_extra()
        run('--link', str(obj), sources=('main.ult',), status='miss'); execute()
        run('--link', str(obj), sources=('main.ult',), status='hit')
        old = obj.stat(); extra.write_text('int answer(void) { return 43; }\n'); compile_extra()
        os.utime(obj, ns=(old.st_atime_ns, old.st_mtime_ns))
        run('--link', str(obj), sources=('main.ult',), status='miss'); execute(1)
        if shutil.which('ar'):
            archive = work / 'extra.a'
            subprocess.run(['ar', 'rcs', str(archive), str(obj)], check=True)
            run('--link', str(archive), sources=('main.ult',), status='miss'); execute(1)
            run('--link', str(archive), sources=('main.ult',), status='hit')
            extra.write_text('int answer(void) { return 42; }\n'); compile_extra()
            subprocess.run(['ar', 'rcs', str(archive), str(obj)], check=True)
            run('--link', str(archive), sources=('main.ult',), status='miss'); execute()
    elif case == 'bypass':
        extra = work / 'extra.c'; extra.write_text('int answer(void) { return 42; }\n')
        for _ in range(2):
            run('--link', str(extra), sources=('main.ult',), status='bypass'); execute()
            run('--library', 'm', status='bypass'); execute()
            run('--runtime-source', status='bypass'); execute()
        if sys.platform.startswith('linux') and shutil.which('ar'):
            obj = work / 'extra.o'; archive = work / 'thin.a'
            subprocess.run([str(clang), '-c', str(extra), '-o', str(obj)], check=True)
            subprocess.run(['ar', 'rcsT', str(archive), str(obj)], check=True)
            run('--link', str(archive), sources=('main.ult',), status='bypass'); execute()
        assert not cache.exists()
    elif case == 'failure':
        run(status='miss'); original = output.read_bytes(); entry = record().read_bytes()
        other.write_text('bad syntax!\n')
        p = run(ok=False); assert 'UltimaBuild: linking' not in p.stdout
        assert output.read_bytes() == original and record().read_bytes() == entry
        other.write_text('int unrelated(void) { return 42; }\n')
        p = run(status='miss', ok=False); assert 'Link failed' in p.stderr
        assert output.read_bytes() == original and record().read_bytes() == entry
        execute()
        other.write_text('int answer(void) { return 42; }\n'); run(status='hit')
        for invalid in (('--link-cache', str(cache)), ('--link-cache-stamp', str(stamp))):
            p = run(cache_opts=invalid, ok=False); assert p.returncode == 2
        p = run(dest=stamp, ok=False); assert stamp.read_text() == 'test toolchain version 1\n'
    elif case == 'concurrent':
        def one(i):
            dest = work / f'parallel-{i}.exe'
            run(dest=dest, status='miss'); execute(dest=dest)
            run(dest=dest, status='hit'); execute(dest=dest)
        with ThreadPoolExecutor(max_workers=3) as pool:
            list(pool.map(one, range(3)))
        assert len(list(cache.glob('*.ulc'))) == 3
    else:
        raise AssertionError(case)
    assert not list(work.glob('*.ultima-build-*'))
    assert not list(cache.glob('*.tmp.*'))
