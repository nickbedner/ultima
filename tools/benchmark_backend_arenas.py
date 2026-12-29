"""Compare backend scratch and driver storage with an earlier compiler."""
import argparse
import json
from pathlib import Path
import statistics
import subprocess
import tempfile


def measure(compiler, work, source, flags):
    result = subprocess.run([str(compiler), '--profile-compile=json', '-Odev', *flags, str(source)],
                            cwd=work, capture_output=True, text=True, check=True)
    return next(json.loads(line) for line in result.stderr.splitlines()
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
    compilers = {'new': args.compiler.resolve()}
    if args.baseline:
        compilers = {'baseline': args.baseline.resolve(), **compilers}
    reports = []
    with tempfile.TemporaryDirectory(prefix='ultima-backend-bench-') as directory:
        work = Path(directory)
        nested = ('struct Pair alias Pair { u32 x, y; };\n'
                  'struct Outer alias Outer { Pair p; u32 z; };\n'
                  'global Outer[2048] data = {' + ','.join('{{%d,%d},%d}' % (i, i+1, i+2) for i in range(2048)) + '};\n'
                  'i64 main() { print(data[2047].p.y + data[0].z); return 0; }\n')
        cases = [('nested_constants', nested, ['-c', '-o', 'sample.obj']),
                 ('small_executable', 'i64 main() { print(42); return 0; }\n', ['-o', 'sample.exe'])]
        for name, text, flags in cases:
            source = work / (name + '.ult')
            source.write_text(text, encoding='utf-8')
            samples = {key: [] for key in compilers}
            for compiler in compilers.values():
                measure(compiler, work, source, flags)
            for i in range(args.repeats):
                for key in (list(compilers) if i % 2 == 0 else list(reversed(compilers))):
                    samples[key].append(measure(compilers[key], work, source, flags))
            for key, values in samples.items():
                reports.append({'workload': name, 'compiler': key,
                    'total_ms': statistics.median(p['total_ms'] for p in values),
                    'ir_ms': statistics.median(p['stages']['ir_generation']['ms'] for p in values),
                    'link_ms': statistics.median(p['stages']['link']['ms'] for p in values),
                    'arenas': {k: a for k, a in values[-1]['arenas'].items()
                               if k in ('backend_scratch', 'driver_storage', 'object_cache_temporary')}})
    if args.json:
        print(json.dumps(reports, indent=2))
    else:
        for r in reports:
            print(f"{r['workload']:20} {r['compiler']:10} total {r['total_ms']:8.3f} ms  IR {r['ir_ms']:8.3f} ms  link {r['link_ms']:8.3f} ms")
            for key, a in r['arenas'].items():
                print(f"  {key}: {a['allocations']} requests, {a['blocks']} mappings, {a['peak_bytes']} peak bytes, {a['reused_blocks']} reuses")


if __name__ == '__main__':
    main()
