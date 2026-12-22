"""Development mode structural checks; no machine-dependent timing assertions."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
root = Path(sys.argv[2]).resolve()
case = sys.argv[3]
source = root / 'examples/compile_profile/comptime.ult'


def run(*args, ok=True):
    p = subprocess.run([str(compiler), *map(str, args)], cwd=work,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    assert (p.returncode == 0) == ok, (p.returncode, p.stderr, p.stdout[-1000:])
    return p


def profile(p):
    return next(json.loads(line) for line in p.stderr.splitlines()
                if line.startswith('{"version":1,"kind":"compile_profile"'))


def build_run(sample, *flags):
    run(*flags, sample, '-o', 'program.exe')
    return subprocess.check_output([str(work / 'program.exe')], cwd=work)


with tempfile.TemporaryDirectory(prefix='ultima-dev-') as directory:
    work = Path(directory)
    if case in ('dev_profile', 'legacy_dump', 'force_dump', 'suppress_dump'):
        flags = {'dev_profile': ['-Odev'], 'legacy_dump': [],
                 'force_dump': ['-Odev', '--dump-tokens'],
                 'suppress_dump': ['-O2', '--no-token-dump']}[case]
        p = run(*flags, '--profile-compile=json', '-c', source, '-o', 'test.obj')
        d = profile(p)
        dump = case in ('legacy_dump', 'force_dump')
        assert ('Token kind:' in p.stdout) == dump
        assert d['stages']['token_dump']['calls'] == int(dump)
        assert bool(d['stages']['optimization']['calls']) == (case != 'legacy_dump')
        assert (work / 'test.obj').stat().st_size > 0
    elif case == 'check':
        p = run('-Odev', '--check', '--diagnostic-format=json', '--profile-compile=json', source)
        assert json.loads(p.stdout)['diagnostics'] == []
        d = profile(p)
        assert all(d['stages'][stage]['calls'] == 0 for stage in ('token_dump', 'optimization', 'object_generation', 'link'))
    elif case in ('check_dump', 'duplicate', 'conflict', 'level_duplicate'):
        flags = {'check_dump': ['--check', '--dump-tokens'],
                 'duplicate': ['--no-token-dump', '--no-token-dump'],
                 'conflict': ['--dump-tokens', '--no-token-dump'],
                 'level_duplicate': ['-Odev', '-O2']}[case]
        p = run(*flags, source, ok=False)
        assert p.returncode == 2
    elif case == 'invalid_source':
        bad = work / 'bad.ult'
        bad.write_text('i64 main() { return $; }\n')
        p = run('-Odev', '-c', bad, '-o', 'bad.obj', ok=False)
        assert not (work / 'bad.obj').exists()
    elif case in ('runtime', 'local', 'assembly'):
        samples = {'runtime': ['optimization/kernel.ult', 'compile_profile/comptime.ult', 'loop_optimization/aliases.ult'],
                   'local': ['function_optimization/mixed.ult', 'function_optimization/precise.ult'],
                   'assembly': ['optimization/naked.ult', 'function_optimization/assembly.ult']}[case]
        for sample in samples:
            path = root / 'examples' / sample
            assert build_run(path) == build_run(path, '-Odev'), sample
    elif case == 'separate':
        files = root / 'examples/loop_optimization/separate'
        run('-Odev', '-c', files / 'separate_lib.ult', '-o', 'lib.obj')
        assert build_run(files / 'separate_main.ult', '-Odev', '--link', 'lib.obj').strip() == b'42'
    elif case == 'cache':
        cache = work / 'cache'
        cache.mkdir()
        sample = root / 'examples/loop_optimization/separate/separate_main.ult'
        for word in ('misses', 'hits'):
            p = run('-Odev', '--header-cache', cache, '--header-cache-stats', '-c', sample, '-o', 'test.obj')
            import re
            assert re.search(r'[1-9][0-9]* ' + word, p.stderr), p.stderr
    elif case == 'depfile':
        run('-Odev', '-c', source, '--depfile', 'test.d', '-o', 'test.obj')
        assert source.name in (work / 'test.d').read_text()
    else:
        raise AssertionError(case)
