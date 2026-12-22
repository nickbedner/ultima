#!/usr/bin/env python3
"""Compare precompiled runtime linking with source-per-link compilation."""
import argparse
import json
from pathlib import Path
import statistics
import subprocess
import tempfile
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('compiler', type=Path)
    parser.add_argument('--repeats', type=int, default=7)
    parser.add_argument('--json', action='store_true')
    args = parser.parse_args()
    if args.repeats < 1:
        parser.error('--repeats must be positive')
    root = Path(__file__).resolve().parents[1]
    results = []
    with tempfile.TemporaryDirectory(prefix='ultima-link-bench-') as folder:
        work = Path(folder)
        tiny = work / 'tiny.ult'
        tiny.write_text('i64 main() { print(42); return 0; }\n')
        for sample in (tiny, root / 'examples/optimization/benchmark_array.ult'):
            records = {mode: [] for mode in ('object', 'source')}
            for i in range(args.repeats):
                # Alternate order to reduce bias from process and filesystem warmup.
                for mode in (('source', 'object') if i % 2 == 0 else ('object', 'source')):
                    cmd = [str(args.compiler.resolve()), '-Odev', '--profile-compile=json', str(sample), '-o', 'bench.exe']
                    if mode == 'source':
                        cmd.append('--runtime-source')
                    start = time.perf_counter()
                    p = subprocess.run(cmd, cwd=work, stdout=subprocess.DEVNULL,
                                       stderr=subprocess.PIPE, text=True, check=True)
                    wall = (time.perf_counter() - start) * 1000
                    profile = next(json.loads(line) for line in p.stderr.splitlines()
                                   if line.startswith('{"version":1,"kind":"compile_profile"'))
                    records[mode].append({'link_ms': profile['stages']['link']['ms'], 'process_ms': wall})
            for mode, samples in records.items():
                results.append(dict(workload=sample.stem, mode=mode, samples=samples,
                                    **{key: statistics.median(s[key] for s in samples) for key in samples[0]}))
    if args.json:
        print(json.dumps(results, indent=2))
    else:
        print(f'{"workload":<25} {"runtime":<10} {"link ms":>12} {"process ms":>12}')
        for r in results:
            print(f'{r["workload"]:<25} {r["mode"]:<10} {r["link_ms"]:12.3f} {r["process_ms"]:12.3f}')
        print('Medians; excludes one-time CMake runtime build. Includes executable linking, not running it.')


if __name__ == '__main__':
    main()
