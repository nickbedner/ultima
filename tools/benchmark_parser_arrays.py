"""Compare short functions, nested calls and large initializer parsing."""
import argparse
import json
from pathlib import Path
import statistics
import subprocess
import tempfile


def measure(compiler, source):
    p = subprocess.run([str(compiler), '--check', '--profile-compile=json', str(source)],
                       cwd=source.parent, capture_output=True, text=True, check=True)
    return next(json.loads(line) for line in p.stderr.splitlines()
                if line.startswith('{"version":1,"kind":"compile_profile"'))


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
    with tempfile.TemporaryDirectory(prefix='ultima-array-bench-') as directory:
        work = Path(directory)
        cases = {
            'short_functions': '\n'.join(f'u32 fn_{i}(u32 x) {{ return x + 1; }}' for i in range(100)),
            'nested_calls': 'u32 id(u32 x) { return x; }\n' + '\n'.join(f'u32 fn_{i}() {{ return id(id({i})); }}' for i in range(100)),
            'large_initializer': 'global u32[4096] values = {' + ','.join(str(i) for i in range(4096)) + '};',
        }
        for name, text in cases.items():
            source = work / (name + '.ult')
            source.write_text(text + '\ni64 main() { return 0; }\n', encoding='utf-8')
            samples = {key: [] for key in compilers}
            for compiler in compilers.values():
                measure(compiler, source)
            for i in range(args.repeats):
                keys = list(compilers) if i % 2 == 0 else list(reversed(compilers))
                for key in keys:
                    samples[key].append(measure(compilers[key], source))
            for key, values in samples.items():
                results.append({'workload': name, 'compiler': key,
                    'total_ms': statistics.median(p['total_ms'] for p in values),
                    'parse_ms': statistics.median(p['stages']['parse']['ms'] for p in values),
                    'arenas': {k: v for k, v in values[-1]['arenas'].items()
                               if k in ('parser_arrays', 'parser_builders', 'parser_metadata')},
                    'samples': values})
    if args.json:
        print(json.dumps(results, indent=2))
    else:
        for r in results:
            print(f"{r['workload']:18} {r['compiler']:10} total {r['total_ms']:8.3f} ms  parse {r['parse_ms']:8.3f} ms")
            for key, a in r['arenas'].items():
                print(f"  {key}: {a['allocations']} requests, {a['requested_bytes']} requested bytes, {a['blocks']} mappings, {a['peak_bytes']} peak bytes, {a['rewinds']} rewinds")


if __name__ == '__main__':
    main()
