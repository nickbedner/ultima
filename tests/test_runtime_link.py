"""Check runtime reuse without machine-dependent timing assertions."""
from concurrent.futures import ThreadPoolExecutor
import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile

compiler, root, runtime = [Path(p).resolve() for p in sys.argv[1:4]]
case = sys.argv[4]
source = root / 'examples/compile_profile/comptime.ult'
runtime_source = root / 'src/runtime.c'


def snapshot():
    return runtime.stat().st_mtime_ns, hashlib.sha256(runtime.read_bytes()).digest()


def run(work, *args, ok=True):
    p = subprocess.run([str(compiler), *map(str, args)], cwd=work,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    assert (p.returncode == 0) == ok, (p.returncode, p.stderr, p.stdout[-1000:])
    return p


def executable(work, sample, *args):
    p = run(work, '-Odev', sample, '-o', 'program.exe', *args)
    link = next(line for line in p.stdout.splitlines() if line.startswith('Link:'))
    chosen = runtime_source if '--runtime-source' in args else runtime
    assert f'[{chosen.as_posix()}]' in link.replace('\\', '/'), link
    return subprocess.run([str(work / 'program.exe')], cwd=work, capture_output=True)


before = snapshot()
with tempfile.TemporaryDirectory(prefix='ultima-runtime-') as directory:
    work = Path(directory)
    if case == 'reuse':
        a = executable(work, source)
        b = executable(work, source)
        assert a.returncode == b.returncode == 0 and a.stdout == b.stdout and a.stdout.strip()
    elif case == 'source':
        assert executable(work, source, '--runtime-source').returncode == 0
    elif case == 'compare':
        for name in ('compile_profile/comptime.ult', 'optimization/kernel.ult', 'cpu_specialization/dispatch.ult'):
            a = executable(work, root / 'examples' / name)
            b = executable(work, root / 'examples' / name, '--runtime-source')
            assert a.returncode == b.returncode == 0 and a.stdout == b.stdout and a.stderr == b.stderr
    elif case == 'separate':
        files = root / 'examples/loop_optimization/separate'
        run(work, '-Odev', '-c', files / 'separate_lib.ult', '-o', 'lib.obj')
        assert executable(work, files / 'separate_main.ult', '--link', 'lib.obj').stdout.strip() == b'42'
    elif case == 'parallel':
        def one(i):
            sub = work / str(i)
            sub.mkdir()
            result = executable(sub, source)
            assert result.returncode == 0
            return result.stdout
        with ThreadPoolExecutor(max_workers=4) as pool:
            results = list(pool.map(one, range(4)))
        assert len(set(results)) == 1
    elif case in ('object', 'check'):
        flags = ['-c'] if case == 'object' else ['--check']
        p = run(work, *flags, source)
        assert 'Link:' not in p.stdout
        p = run(work, *flags, '--runtime-source', source, ok=False)
        assert p.returncode == 2
    elif case == 'duplicate':
        assert run(work, '--runtime-source', '--runtime-source', source, ok=False).returncode == 2
    elif case in ('collision', 'depfile_collision', 'alias_collision'):
        if case == 'collision':
            for dest in (runtime, runtime_source):
                for flags in ([], ['-c'], ['--runtime-source']):
                    p = run(work, *flags, source, '-o', dest, ok=False)
                    assert 'must not overwrite the shared runtime' in p.stderr
        elif case == 'depfile_collision':
            p = run(work, '-c', source, '-o', 'out.obj', '--depfile', runtime, ok=False)
            assert 'must not overwrite the shared runtime' in p.stderr
        else:
            import os
            alias = work / 'main.obj'
            os.link(runtime, alias)
            p = run(work, source, '-o', 'out.exe', ok=False)
            assert 'must not overwrite the shared runtime' in p.stderr
    elif case == 'runtime_error':
        sample = root / 'examples/arithmetic_dynamic_zero_div.ult'
        a = executable(work, sample)
        b = executable(work, sample, '--runtime-source')
        assert a.returncode == b.returncode != 0 and a.stderr == b.stderr and b'division by zero' in a.stderr
    elif case == 'external_c':
        (work / 'native code.c').write_text('int answer(void) { return 42; }\n')
        (work / 'main.ult').write_text('extern i32 answer();\ni64 main() { print(answer()); return 0; }\n')
        assert executable(work, work / 'main.ult', '--link', 'native code.c').stdout.strip() == b'42'
    else:
        raise AssertionError(case)
assert snapshot() == before, 'runtime object changed during compilation'
