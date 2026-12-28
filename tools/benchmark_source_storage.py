"""Compare check-only numeric parsing and header-token storage across compilers."""
import argparse
import json
from pathlib import Path
import statistics
import subprocess
import tempfile


def measure(compiler, source, cache=None):
    args = [str(compiler), '--check', '--profile-compile=json', str(source)]
    if cache is not None:
        args += ['--header-cache', str(cache), '--header-cache-stats']
    p = subprocess.run(args, cwd=source.parent, capture_output=True, text=True, check=True)
    profile = next(json.loads(line) for line in p.stderr.splitlines()
                   if line.startswith('{"version":1,"kind":"compile_profile"'))
    return profile, p.stderr


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('compiler', type=Path)
    parser.add_argument('--baseline', type=Path)
    parser.add_argument('--repeats', type=int, default=11)
    parser.add_argument('--json', action='store_true')
    args = parser.parse_args()
    if args.repeats < 1:
        parser.error('--repeats must be positive')
    compilers = {'arena': args.compiler.resolve()}
    if args.baseline:
        compilers = {'baseline': args.baseline.resolve(), **compilers}
    results = []
    with tempfile.TemporaryDirectory(prefix='ultima-source-bench-') as directory:
        work = Path(directory)
        numeric = work / 'numbers.ult'
        numeric.write_text('\n'.join(
            f'{typ} {name}{i}({typ} x) {{\n' + f'x = x + {literal};\n' * 200 + 'return x; }'
            for typ, name, literal in [('u32', 'integer', '12345'), ('f64', 'real', '1.125')]
            for i in range(12)) + '\ni64 main() { return 0; }\n', encoding='utf-8')
        for i in range(30):
            (work / f'h{i}.hult').write_text('@comptime if (false) {\n' +
                f'u32 skipped{i} = 12345 + 67890;\n' * 80 + '}\n', encoding='utf-8')
        headers = work / 'headers.ult'
        headers.write_text(''.join(f'include "h{i}.hult";\n' for i in range(30)) +
                           'i64 main() { return 0; }\n', encoding='utf-8')
        caches = {key: work / ('cache-' + key) for key in compilers}
        for cache in caches.values():
            cache.mkdir()
        for name, source, cached in [('numbers', numeric, False),
                                     ('headers_uncached', headers, False),
                                     ('headers_warm', headers, True)]:
            samples = {key: [] for key in compilers}
            for key, compiler in compilers.items():
                _, stderr = measure(compiler, source, caches[key] if cached else None)
                if cached and '30 misses, 30 writes' not in stderr:
                    raise RuntimeError(f'Cache not populated: {stderr}')
            for i in range(args.repeats):
                keys = list(compilers) if i % 2 == 0 else list(reversed(compilers))
                for key in keys:
                    profile, stderr = measure(compilers[key], source, caches[key] if cached else None)
                    if cached and '30 hits, 0 misses, 0 writes' not in stderr:
                        raise RuntimeError(f'Expected warm cache: {stderr}')
                    samples[key].append(profile)
            for key, values in samples.items():
                result = {'workload': name, 'compiler': key,
                          'total_ms': statistics.median(p['total_ms'] for p in values),
                          'parse_ms': statistics.median(p['stages']['parse']['ms'] for p in values),
                          'arenas': {k: v for k, v in values[-1].get('arenas', {}).items()
                                     if k in ('parser_sources', 'header_tokens', 'parser_temporary', 'parser_metadata')},
                          'samples': values}
                results.append(result)
    if args.json:
        print(json.dumps(results, indent=2))
    else:
        for r in results:
            print(f"{r['workload']:18} {r['compiler']:10} total {r['total_ms']:8.3f} ms  parse {r['parse_ms']:8.3f} ms")
            for key, a in r['arenas'].items():
                print(f"  {key}: {a['allocations']} requests, {a['blocks']} mappings, {a['reused_blocks']} reuses, {a['peak_bytes']} peak mapped bytes")


if __name__ == '__main__':
    main()
