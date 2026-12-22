#!/usr/bin/env python3
"""Compare uncached compilation, cache misses, and validated object-cache hits."""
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
    parser.add_argument('--level', choices=['Odev', 'O0', 'O1', 'O2', 'O3', 'Os', 'Oz'], default='O2')
    parser.add_argument('--json', action='store_true')
    args = parser.parse_args()
    if args.repeats < 1:
        parser.error('--repeats must be positive')
    compiler = args.compiler.resolve()
    results = []
    with tempfile.TemporaryDirectory(prefix='ultima-object-bench-') as directory:
        work = Path(directory)
        # Shared headers, ordinary native code, and larger optimized functions.
        (work/'value.hult').write_text('const u32 SEED = 42;\n')
        (work/'small.ult').write_text('include "value.hult"; u32 sample(u32 x) { return x + SEED; }')
        (work/'array.ult').write_text('''include "value.hult";
void transform(u32* result, u32* input, u32 count) {
  for (u32 i = 0; i < count; i++) { result[i] = input[i] * 3 + SEED; }
}''')
        (work/'large.ult').write_text('include "value.hult";\n' + ''.join(
            f'u32 transform{j}(u32 x) {{\n' + ''.join(
                f'x = x * (u32)1664525 + (u32){i+1};\n' for i in range(240))
            + 'return x + SEED;\n}\n' for j in range(12)))
        for name in ('small','array','large'):
            samples = {mode: [] for mode in ('uncached','miss','hit')}
            base = [str(compiler), '-'+args.level, '--no-token-dump', '--profile-compile=json', '-c', name+'.ult']
            cache = work / ('cache-'+name)
            for i in range(args.repeats):
                # Cold miss and following hit use distinct output paths.
                # Delete only this benchmark's bundle, not a user's cache.
                for file in cache.glob('*.uoc'): file.unlink()
                for mode in ('uncached','miss','hit'):
                    cmd = base + ['-o',mode+'.obj']
                    if mode != 'uncached':
                        cmd += ['--object-cache',str(cache)]
                    start = time.perf_counter()
                    p = subprocess.run(cmd,cwd=work,stdout=subprocess.DEVNULL,stderr=subprocess.PIPE,text=True,check=True)
                    wall = (time.perf_counter()-start)*1000
                    data = next(json.loads(line) for line in p.stderr.splitlines() if line.startswith('{"version":1,"kind":"compile_profile"'))
                    if mode != 'uncached':
                        assert data['object_cache']['status'] == mode, data
                        if mode == 'miss': assert data['object_cache']['stored'], data
                    data['process_ms'] = wall
                    samples[mode].append(data)
                assert (work/'uncached.obj').read_bytes() == (work/'miss.obj').read_bytes() == (work/'hit.obj').read_bytes()
            for mode, rows in samples.items():
                results.append(dict(workload=name, mode=mode,
                                    total_ms=statistics.median(row['total_ms'] for row in rows),
                                    process_ms=statistics.median(row['process_ms'] for row in rows),
                                    samples=rows))
    if args.json:
        print(json.dumps(results,indent=2))
    else:
        print(f'{"Workload":<12} {"Mode":<12} {"Compiler ms":>12} {"Process ms":>12}')
        for row in results:
            print(f'{row["workload"]:<12} {row["mode"]:<12} {row["total_ms"]:12.3f} {row["process_ms"]:12.3f}')
        print('Medians; process time includes startup and shutdown. No linking.')


if __name__ == '__main__':
    main()
