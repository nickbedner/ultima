#!/usr/bin/env python3
"""Compare warm token-cache and uncached check times on a lexer-heavy input."""
import argparse
from pathlib import Path
import statistics
import subprocess
import tempfile
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('compiler', type=Path)
    parser.add_argument('--runs', type=int, default=12)
    args = parser.parse_args()
    if args.runs < 1:
        parser.error('--runs must be positive')
    compiler = str(args.compiler.resolve(strict=True))
    with tempfile.TemporaryDirectory(prefix='ultima-cache-benchmark-') as work:
        root = Path(work)
        cache = root / 'cache'
        cache.mkdir()
        for i in range(8):
            line = f'i32 example_{i}_identifier = (some_long_name + another_long_name) * 12345;\n'
            (root / f'header{i}.hult').write_text('@comptime if (false) {\n' + line * 16000 + '}\n')
        (root / 'main.ult').write_text(''.join(f'include "header{i}.hult";\n' for i in range(8)))
        base = [compiler, '--check', '-c', 'main.ult']
        options = ['--header-cache', str(cache), '--header-cache-stats']

        def run(extra):
            start = time.perf_counter()
            result = subprocess.run(base + extra, cwd=work, stdout=subprocess.DEVNULL,
                                    stderr=subprocess.PIPE, check=True, timeout=120)
            return time.perf_counter() - start, result.stderr.decode().strip()

        cold, stats = run(options)
        if '8 misses, 8 writes' not in stats:
            raise RuntimeError(f'Cold cache was not populated: {stats}')
        uncached, warm = [], []
        for i in range(args.runs):
            for samples, extra in ((uncached, []), (warm, options)) if i % 2 else ((warm, options), (uncached, [])):
                elapsed, stats = run(extra)
                if extra and '8 hits, 0 misses, 0 writes' not in stats:
                    raise RuntimeError(f'Expected warm cache: {stats}')
                samples.append(elapsed)
        a, b = statistics.median(uncached), statistics.median(warm)
        print(f'Cold cache: {cold * 1000:.1f} ms')
        print(f'Uncached median: {a * 1000:.1f} ms')
        print(f'Warm cache median: {b * 1000:.1f} ms')
        print(f'Warm speedup: {a / b:.2f}x')
        print('Source bytes:', sum(p.stat().st_size for p in root.glob('*.hult')))
        print('Cache bytes:', sum(p.stat().st_size for p in cache.glob('*.cache')))


if __name__ == '__main__':
    main()
