"""Compare compiler-owned arena allocation metrics and frontend time.

Pass the current compiler and optionally its predecessor. No third-party Python
packages are required. Check-only workloads isolate frontend changes.
"""
import argparse
import json
from pathlib import Path
import statistics
import subprocess
import tempfile


def workloads():
    functions = [f'u32 f{i}(u32 x) {{\n' + 'x = x * 3 + 1;\n' * 200 + 'return x;\n}' for i in range(12)]
    yield 'parser', '\n'.join(functions) + '\ni64 main() { return 0; }\n'
    yield 'identifier_heavy', '\n'.join(f'u32 f{i}(u32 position) {{\n' + 'position = position + 1;\n' * 200 + 'return position;\n}' for i in range(12)) + '\ni64 main() { return 0; }\n'
    yield 'conditional_prefix', 'const N = 42;\n' + ''.join(f'@comptime if (N == 42) {{ const C{i} = N; }} else {{ const C{i} = 0; }}\n' for i in range(20)) + 'i64 main() { print(C19); return 0; }\n'
    vector_source = '''vector u32[4] make() {
  vector u32[4] v = (vector u32[4])0;
  for (u32 i = 0; i < 500; i++) {
    vector u32[4] t = (vector u32[4])1;
    v = v + t;
  }
  return v;
}
const V = make();
i64 main() { print(V[0]); return 0; }
'''
    yield 'comptime_scratch', vector_source
    yield 'repeated_scratch', vector_source.replace('const V = make();', ''.join(f'const V{i} = make();\n' for i in range(20)) + 'const V = V19;')
    yield 'small_repeated_scratch', vector_source.replace('i < 500', 'i < 1').replace('const V = make();', ''.join(f'const V{i} = make();\n' for i in range(100)) + 'const V = V99;')

    yield 'semantic_constants', 'vector u8[64] make(u8 base) { return (vector u8[64])base + (vector u8[64])1; }\n' + ''.join(f'const V{i} = make((u8){i});\n' for i in range(80)) + 'u8 fetch(u32 i) { return V0[i] + V79[i]; }\ni64 main() { print(fetch(3)); return 0; }\n'


# Both workloads perform many calls within the existing interpreter budget.
def frame_workloads():
    yield 'frame_calls', """u32 bump(u32 x) { return x + 1; }
u32 sum(u32 n) { u32 result = 0; for (u32 i = 0; i < n; i++) result += bump(i); return result; }
const V = sum(2000);
i64 main() { print(V); return 0; }
"""
    yield 'frame_recursive', """u32 tree(u32 n) { if (n == 0) return 1; return tree(n - 1) + tree(n - 1); }
const V = tree(9);
i64 main() { print(V); return 0; }
"""

    # Larger contexts exercise lazy chunks, and many globals exercise sharing.
    yield 'frame_many_locals', 'u32 f(u32 n) {\n' + ''.join(f'  u32 a{i} = n + {i};\n' for i in range(24)) + '  if (n == 0) return a23;\n  return f(n - 1) + a0 + a23;\n}\nconst V = f(40);\ni64 main() { print(V); return 0; }\n'
    yield 'frame_many_globals', ''.join(f'const u32 G{i} = {i};\n' for i in range(160)) + 'u32 bump(u32 x) { return x + G159; }\nu32 sum() { u32 s = 0; for (u32 i = 0; i < 1000; i++) s += bump(i); return s; }\nconst V = sum();\ni64 main() { print(V); return 0; }\n'


def measure(compiler, source):
    result = subprocess.run([str(compiler), '--check', '--profile-compile=json', str(source)],
                            cwd=source.parent, capture_output=True, text=True, check=True)
    return next(json.loads(line) for line in result.stderr.splitlines()
                if line.startswith('{"version":1,"kind":"compile_profile"'))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('compiler', type=Path)
    parser.add_argument('--baseline', type=Path)
    parser.add_argument('--repeats', type=int, default=7)
    parser.add_argument('--json', action='store_true')
    args = parser.parse_args()
    if args.repeats < 1:
        parser.error('--repeats must be positive')
    compilers = {'arena': args.compiler.resolve()}
    if args.baseline:
        compilers = {'baseline': args.baseline.resolve(), **compilers}
    results = []
    with tempfile.TemporaryDirectory(prefix='ultima-arena-bench-') as path:
        source = Path(path) / 'sample.ult'
        for name, text in (*workloads(), *frame_workloads()):
            source.write_text(text, encoding='utf-8')
            # Warm file cache, then interleave builds to reduce time drift.
            for compiler in compilers.values():
                measure(compiler, source)
            samples = {key: [] for key in compilers}
            for _ in range(args.repeats):
                for key, compiler in compilers.items():
                    samples[key].append(measure(compiler, source))
            for key, values in samples.items():
                result = {'workload': name, 'compiler': key,
                          'total_ms': statistics.median(p['total_ms'] for p in values),
                          'parse_ms': statistics.median(p['stages']['parse']['ms'] for p in values),
                          'semantic_ms': statistics.median(p['stages']['semantic']['ms'] for p in values),
                          'arenas': values[-1].get('arenas'), 'identifiers': values[-1].get('identifiers'), 'samples': values}
                results.append(result)
    if args.json:
        print(json.dumps(results, indent=2))
    else:
        for r in results:
            print(f"{r['workload']:20} {r['compiler']:10} total {r['total_ms']:8.3f} ms  parse {r['parse_ms']:8.3f} ms  semantic {r['semantic_ms']:8.3f} ms")
            if r['identifiers'] is not None:
                i = r['identifiers']
                print(f"  identifiers: {i['requests']} requests / {i['unique']} unique; {i['input_bytes']} input bytes / {i['unique_bytes']} unique bytes")
            for name, a in (r['arenas'] or {}).items():
                print(f"  {name}: {a['allocations']} allocations / {a['blocks']} blocks / {a.get('reused_blocks', 0)} reuses; {a['requested_bytes']} requested bytes; {a['peak_bytes']} peak mapped bytes")


if __name__ == '__main__':
    main()
