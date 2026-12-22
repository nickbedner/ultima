"""Portable structural tests; never assert machine-dependent timing thresholds."""
import json
import re
from pathlib import Path
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
root = Path(sys.argv[2]).resolve()
case = sys.argv[3]
examples = root / 'examples'
source = examples / 'compile_profile/comptime.ult'


def run(*args, ok=True):
    p = subprocess.run([str(compiler), *map(str, args)], cwd=work,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    assert (p.returncode == 0) == ok, (p.returncode, p.stderr, p.stdout[-1000:])
    return p


def record(p, mode):
    lines = [json.loads(line) for line in p.stderr.splitlines() if line.startswith('{"version":1,"kind":"compile_profile"')]
    assert len(lines) == 1, p.stderr
    d = lines[0]
    assert d['mode'] == mode and d['total_ms'] >= 0
    expected = set('source_read token_dump parse semantic prepare ir_generation optimization verification object_generation backend_cleanup dependency_file link'.split())
    assert set(d['stages']) == expected
    assert set(d['detail']) == {'comptime', 'target_setup'}
    for value in [*d['stages'].values(), *d['detail'].values()]:
        assert value['ms'] >= 0 and isinstance(value['calls'], int) and value['calls'] >= 0
        if not value['calls']:
            assert value['ms'] == 0
    assert sum(v['ms'] for v in d['stages'].values()) <= d['total_ms'] + 0.02, d
    assert d['comptime_steps'] >= 0
    for name in ('source_read', 'parse', 'semantic'):
        assert d['stages'][name]['calls'] == 1
    return d


with tempfile.TemporaryDirectory(prefix='ultima-profile-') as directory:
    work = Path(directory)
    flag = '--profile-compile=json'
    if case == 'disabled':
        p = run('--check', source)
        assert 'compile_profile' not in p.stderr and 'Compilation profile' not in p.stderr
    elif case == 'text':
        p = run('--check', '--profile-compile', source)
        assert 'Compilation profile (check, wall time)' in p.stderr and 'Included detail (not additive)' in p.stderr and 'object_generation' in p.stderr and '(skipped)' in p.stderr
    elif case == 'check':
        d = record(run('--check', flag, source), 'check')
        for name in ('token_dump', 'ir_generation', 'optimization', 'object_generation', 'link'):
            assert d['stages'][name]['calls'] == 0
        assert d['detail']['comptime']['calls'] > 0 and d['comptime_steps'] > 2000
    elif case == 'diagnostic_json':
        p = run('--check', '--diagnostic-format=json', flag, source)
        assert json.loads(p.stdout)['diagnostics'] == []
        record(p, 'check')
    elif case == 'layout':
        d = record(run('--check', flag, examples / 'compile_profile/layout.ult'), 'check')
        assert d['detail']['target_setup']['calls'] > 0 and d['detail']['comptime']['calls'] >= 2
    elif case == 'cache':
        header_source = examples / 'loop_optimization/separate/separate_main.ult'
        cache = work / 'cache'
        cache.mkdir()
        for keyword in ('misses', 'hits'):
            p = run('-c', flag, '--header-cache', cache, '--header-cache-stats', header_source, '-o', 'x.obj')
            record(p, 'object')
            assert re.search(r'[1-9][0-9]* ' + keyword, p.stderr), p.stderr
    elif case == 'depfile':
        d = record(run('-c', flag, '--depfile', 'x.d', source, '-o', 'x.obj'), 'object')
        assert d['stages']['dependency_file']['calls'] == 1 and (work / 'x.d').exists()
    elif case == 'link':
        d = record(run(flag, source, '-o', 'x.exe'), 'executable')
        assert d['stages']['link']['calls'] == 1
        actual = subprocess.check_output([str(work / 'x.exe')], cwd=work)
        run(source, '-o', 'y.exe')
        assert actual == subprocess.check_output([str(work / 'y.exe')], cwd=work)
    elif case in ('duplicate', 'invalid', 'failure'):
        args = {'duplicate': [flag, '--profile-compile'], 'invalid': ['--profile-compile=csv'], 'failure': [flag]}[case]
        p = run('--check', *args, examples / 'comptime/bad_call_budget.ult' if case == 'failure' else source, ok=False)
        assert '"kind":"compile_profile"' not in p.stderr
    else:
        options = [] if case in ('default', 'local') else ['-' + case]
        sample = examples / 'loop_optimization/machine.ult' if case == 'local' else source
        d = record(run('-c', flag, *options, sample, '-o', 'x.obj'), 'object')
        assert (work / 'x.obj').stat().st_size > 0
        assert d['stages']['object_generation']['calls'] == 1 and d['stages']['link']['calls'] == 0
        assert bool(d['stages']['optimization']['calls']) == (case not in ('default', 'O0'))
