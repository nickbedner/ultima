#!/usr/bin/env python3
"""Measure compiler phases with repeated wall-clock samples (standard library only)."""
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
    parser.add_argument('--levels', nargs='+', choices=['default', 'Odev', 'O0', 'O1', 'O2', 'O3', 'Os', 'Oz'], default=['default', 'O2'])
    parser.add_argument('--mode', choices=['check', 'object', 'executable'], default='object')
    parser.add_argument('--generated', action='store_true', help='include a generated 94 KB arithmetic-heavy object workload')
    parser.add_argument('--json', action='store_true', help='print raw samples and median stage times as JSON')
    args = parser.parse_args()
    if args.repeats < 1:
        parser.error('--repeats must be positive')
    root = Path(__file__).resolve().parents[1]
    samples = ['examples/optimization/benchmark.ult', 'examples/optimization/benchmark_array.ult', 'examples/compile_profile/comptime.ult', 'examples/compile_profile/layout.ult']
    results = []
    with tempfile.TemporaryDirectory(prefix='ultima-compile-bench-') as directory:
        work = Path(directory)
        if args.generated and args.mode != 'object':
            parser.error('--generated requires --mode object')
        if args.generated:
            generated = work / 'generated.ult'
            generated.write_text(''.join(
                f'u32 transform{j}(u32 x) {{\n' + ''.join(
                    f'x = x * (u32)1664525 + (u32){i+1};\n' for i in range(240))
                + 'return x;\n}\n' for j in range(12)))
            samples.append(str(generated))
        for source in samples:
            for level in args.levels:
                command = [str(args.compiler.resolve()), '--profile-compile=json']
                if level != 'default':
                    command.append('-' + level)
                if args.mode == 'check':
                    command.append('--check')
                elif args.mode == 'object':
                    command += ['-c', '-o', 'bench.obj']
                else:
                    command += ['-o', 'bench.exe']
                command.append(str(root / source))
                records = []
                for _ in range(args.repeats):
                    start = time.perf_counter()
                    p = subprocess.run(command, cwd=work, stdout=subprocess.DEVNULL,
                                       stderr=subprocess.PIPE, text=True, check=True)
                    wall = (time.perf_counter() - start) * 1000
                    record = next(json.loads(line) for line in p.stderr.splitlines()
                                  if line.startswith('{"version":1,"kind":"compile_profile"'))
                    record['process_ms'] = wall
                    records.append(record)
                medians = {name: statistics.median(r['stages'][name]['ms'] for r in records) for name in records[0]['stages']}
                details = {name: statistics.median(r['detail'][name]['ms'] for r in records) for name in records[0]['detail']}
                results.append(dict(source=source, level=level, stages_ms=medians, detail_ms=details,
                                    total_ms=statistics.median(r['total_ms'] for r in records),
                                    process_ms=statistics.median(r['process_ms'] for r in records), samples=records))
    if args.json:
        print(json.dumps(results, indent=2))
    else:
        print(f'{"workload":<25} {"level":<8} {"parse":>9} {"semantic":>9} {"CT*":>9} {"IR":>9} {"opt":>9} {"object":>9} {"link":>9} {"total":>9} {"process":>9}')
        for row in results:
            s = row['stages_ms']
            nums = [s['parse'], s['semantic'], row['detail_ms']['comptime'], s['ir_generation'], s['optimization'], s['object_generation'], s['link'], row['total_ms'], row['process_ms']]
            print(f'{Path(row["source"]).stem:<25} {row["level"]:<8}' + ''.join(f' {n:9.3f}' for n in nums))
        print('Median milliseconds. CT* is included detail, not additive. Process includes startup and shutdown.')


if __name__ == '__main__':
    main()
