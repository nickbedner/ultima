"""Correctness and small integration checks for the engine benchmark runner."""
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / 'tools' / 'benchmark_engine_pgo.py'
spec = importlib.util.spec_from_file_location('engine_bench', TOOL)
bench = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bench)


def oracle():
    # Independently checked with equivalent native C kernels, 64 rounds.
    expected = {
        'entities': [71636251, 71683361, 71662427, 71704550, 71686011],
        'terrain': [1407319431, 1407374068, 1407590142, 1408098731, 1407596453],
        'physics': [3367880, 3366960, 3366944, 3368520, 3368712],
        'audio': [33362441, 33339850, 33319258, 33304644, 33284868],
        'dispatch': [3171869053, 2535730047, 781481679, 3879964342, 1228836419],
        'pool': [3403921312, 709829519, 3269370127, 1911778215, 3133807079],
    }
    assert not set(bench.TRAIN) & set(bench.TEST)
    for name, values in expected.items():
        assert [bench.reference(name, s, 64) for s in bench.TRAIN + bench.TEST] == values, name
    with tempfile.TemporaryDirectory() as folder:
        work = Path(folder) / 'source'
        assert bench.prepare(work, 'entities', 64) == ['main.ult', 'entities.ult', 'mix.ult']
        assert 'workload((u32)input, 64)' in (work / 'main.ult').read_text()
        # A successful child exit does not excuse incorrect output.
        original = bench.command
        try:
            bench.command = lambda *args: (subprocess.CompletedProcess([], 0, b'123\n', b''), 1.0)
            try:
                bench.checked_run(Path('fake.exe'), work, {}, 1, 55, 456)
            except RuntimeError as error:
                assert 'expected 456' in str(error)
            else:
                raise AssertionError('incorrect checksum accepted')
        finally:
            bench.command = original
    print('All 30 independent oracle checks and checksum rejection passed')


def integration(kind, driver, compiler, clang=None):
    args = [sys.executable, str(TOOL), driver, '--compiler', compiler, '--rounds', '2',
            '--repeats', '1', '--jobs', '2', '--json']
    if kind == 'native':
        args += ['--configs', 'O2']
        workloads, configs = bench.WORKLOADS, ('O2',)
    else:
        # Skip only if the optional toolchain prerequisites cannot link a trivial C probe.
        clang = Path(clang).resolve()
        profdata = clang.with_name('llvm-profdata' + clang.suffix)
        if not profdata.is_file():
            found = shutil.which('llvm-profdata')
            if not found:
                print('llvm-profdata unavailable'); return 77
            profdata = Path(found)
        with tempfile.TemporaryDirectory() as folder:
            work = Path(folder)
            (work / 'probe.c').write_text('int main(void){return 0;}\n')
            p = subprocess.run([str(clang), '-O3', '-flto=thin', '-fuse-ld=lld', '-fprofile-generate',
                                'probe.c', '-o', 'probe.exe'], cwd=work, capture_output=True, timeout=60)
            if p.returncode:
                print('ThinLTO/profile runtime unavailable:', p.stderr.decode(errors='replace')); return 77
        args += ['--profdata', str(profdata), '--configs', 'thin-pgo', '--workloads', 'dispatch']
        workloads, configs = ('dispatch',), ('thin-pgo',)
    p = subprocess.run(args, capture_output=True, text=True, timeout=240)
    assert p.returncode == 0, p.stderr[-8000:]
    report = json.loads(p.stdout)
    assert report['schema'] == 1 and set(report['workloads']) == set(workloads)
    for name in workloads:
        rec = report['workloads'][name]
        for seed in bench.TEST:
            assert rec['checksums'][str(seed)] == bench.reference(name, seed, 2)
        assert set(rec['builds']) == set(configs)
        for config in configs:
            entry = rec['builds'][config]
            assert len(entry['samples_ms']) == 1 and len(entry['samples_ms'][0]) == 2
            assert entry['executable_bytes'] > 0 and entry['median_pair_ms'] > 0
            if 'pgo' in config:
                assert len(entry['training_run_ms']) == len(bench.TRAIN) and entry['profile_bytes'] > 0
    print(kind, 'engine benchmark integration passed')
    return 0


if __name__ == '__main__':
    if sys.argv[1] == 'oracle':
        oracle()
    else:
        sys.exit(integration(*sys.argv[1:]))
